# Koskari Evaluator: Operation and Control Flow

This document describes the operation of the koskari evaluator in `koskari/lib/eval.c`: the threaded dispatch and the boundary it returns to, how opcodes are invoked and how control transfers between them, exception handling, control transit (event-driven handle/unwind model), transfer goals, tail calls, call installs, CPS resumes, and resumption paths.

Implementation reference: `koskari/lib/eval.c`, `koskari/lib/compat.h` and the per-version `koskari/lib/compat_3*.h` (the eval breaker probes `koskari_eval_breaker_locate_tstate` and `koskari_gil_drop_requested`), `koskari/lib/eval/eval_chain.c` (included into `eval.c`; transfer goal drain), `koskari/lib/eval.h` (including suspension tagging and the Python await/resume bridge fields), `koskari/lib/dynchain.c` / `koskari/lib/dynchain.h` / `koskari/lib/dynchain/dyn_walk.c` / `koskari/lib/dynchain/xfer_plan.c` (walk and xfer units are `#include`d by `dynchain.c`), `koskari/lib/xfer_goal.c` / `koskari/lib/xfer_goal.h` (the transfer goal step).

---

## 1. High-Level Structure

### 1.1 Entry Point

```c
KosOpResult koskari_eval(KosContext *ctx, KosTlsState *s,
                         PyObject *send_val, PyObject *throw_typ,
                         PyObject *throw_exc);
```

The evaluator runs until it hits a **boundary event** (return, raise, yield, await) or a fatal error. It returns a `KosOpResult`:
- **`KOS_RES_RETURN`** / **`KOS_RES_YIELD`** / **`KOS_RES_AWAIT`**: Normal boundary; `val` holds the delivered value (new ref; caller owns).
- **`KOS_RES_RAISE`**: Exception boundary; `PyErr` is set; `val` is NULL.
- **`KOS_RES_FATAL`**: Hard internal fault; `PyErr` is also set.

`s` is the calling thread's record (`KosTlsState *`, from `kos_tls_current`), or NULL to resolve it at entry. `send_val` and `throw_typ`/`throw_exc` are the resume arguments (both may be NULL for a fresh start or null resume).

`koskari_eval` refuses, before any state is set up, a NULL context, a context whose `KOS_CTX_RUNNING` flag is set (an eval on a C stack already holds it) or whose `KOS_CTX_CLEARED` flag is set, and FAST-slot code over a namespace without fast slots. It then resolves the thread record when the caller passed none, refuses an entry past the eval nesting limit (**`kos_eval_check_nesting`**), checks the thread state's C recursion guard (**`kos_recursion_enter`**, per version in `compat_3*.h`: a counted level through 3.13, a C stack limit test on 3.14), and enters via **`kos_tls_enter_drive(s, ctx)`**, which holds the record for the eval, pushes the context onto its stack, and raises the token's live depth (`domain.c`); **`KosContext_EvalEnter(ctx, tstate)`** (`eval/eval_drive.c`) then sets the context's `breaker` and `terminal` for the eval from that thread state, and the context is marked running. A boundary entry's call recorded on the context (`KosContext.entry_call`) is installed first (`eval_phase_entry_call`), ahead of the entry phase. On exit (including error paths through **`koskari_eval_cleanup`**), **`KosContext_EvalExit`** flushes `pc`/`acting_pc` into the frame and moves a staged delivery onto its code-less frame's stack, the eval leaves via **`kos_tls_leave_drive(s, ctx)`**, and **`kos_recursion_leave`** gives the level back where one was counted. The context is the one record of the computation: the phase helpers, the prologue, and every opcode handler, event and resume take **`ctx`**, and its live registers (`dyn_top`, `frame`, `block`, `namespace`, `pc`, `acting_pc`) stay in sync with the chain via **`kos_dyn_resync_after_push`**, **`kos_dyn_commit_dyn_top`** (incremental pop retarget), and **`kos_dyn_resync_chain`** when the chain shape requires a full walk, inside an eval and outside one alike.

Dispatch is **threaded**: each opcode handler is a separate function with the `KosThreadFn` prototype, reached through the handler pointer recorded in its instruction (`KosOp.fn`), and each handler ends by tail-calling the next. Every control transfer is the same kind of tail call into a thread function: the raise walk (`kos_eval_raise`), the return, yield and await events (`kos_return_deliver`, `kos_yield_deliver`, `kos_eval_await`), the control-returned hook (`kos_eval_control_returned`), the breaker service (`kos_eval_poll`), and the prologue itself (`kos_eval_prologue`), which runs the re-entry protocol and tail-calls the instruction at the pc. `koskari_eval` makes one call into the prologue and gets back only a **boundary** result, one the event that produced it marked terminal on the context (`KosContext.terminal`). Requires a compiler that enforces tail calls (clang, or GCC 15+); `eval.h` refuses to build without musttail.

Entry and cleanup also **swap the thread's handler-visible exception state
(`sys.exc_info`) with the context's saved state** (`KosContext.exc_info`, a
`KosExcState` of type, value and tb, swapped through `KosExc_FetchFrom` and
`KosExc_Install`),
so contexts interleaved on one thread never see each other's handled
exception across suspensions. The all-empty common case skips the swap.
Contexts are isolated: a fresh context starts with empty handler state (no
fall-through to the caller's handled exception). See §4.4.

### 1.2 Main Loop Phases

```mermaid
flowchart TD
    subgraph koskari_eval["koskari_eval"]
        P1["Phase 1: eval_phase_entry<br/>Resolve mode from suspension state + send_val/throw_exc"]
        mode_check{"mode?"}
        P2["Phase 2: eval_phase_transfer<br/>Process the active transfer goal; terminal RETURN when no frame remains"]
        Call["r = kos_eval_prologue(ctx, NULL, NULL)"]
        Term{"ctx->terminal<br/>or FATAL?"}
        Fallback["apply_kos_op_result<br/>(a raw result returned instead of tailed)"]
        Out["return through koskari_eval_cleanup"]
    end

    subgraph chain["the chain (tail calls only)"]
        Pro["kos_eval_prologue<br/>poll if the breaker is up;<br/>staged delivery → resume; pending PyErr → process_raise;<br/>goal step; resume set → delivery (§8.2);<br/>then fetch code[pc] and tail-call its handler"]
        Handlers["handler → RESULT_* → handler → ..."]
        Events["kos_eval_raise / kos_return_deliver / kos_yield_deliver /<br/>kos_eval_await / kos_eval_control_returned / kos_eval_poll"]
    end

    P1 --> mode_check
    mode_check -->|"EXCEPTION"| process_raise_1["process_raise → return or REPROLOGUE"]
    mode_check -->|"else"| P2
    P2 --> Call --> Pro
    Pro --> Handlers
    Handlers -->|"RESULT_RAISE / RETURN / AWAIT,<br/>RELAY of a helper's answer,<br/>RESULT_NEXT_POLL with the breaker up"| Events
    Events -->|"threads on"| Handlers
    Events -->|"REPROLOGUE"| Pro
    Handlers -->|"DISPATCH"| Pro
    Events -->|"boundary, marked terminal"| Term
    Term -->|yes| Out
    Term -->|no| Fallback
    Fallback -->|"DISPATCH / REPROLOGUE"| Call
    Fallback -->|terminal| Out
```

The chain returns to `koskari_eval` only with a boundary result: a raise walked to no handler, a recorded AWAIT or YIELD suspension, a root return, or FATAL, each marked on `KosContext.terminal` by the event that made it one. A result that comes back unmarked was returned raw by a producer that did not tail into its event; the loop applies it through `apply_kos_op_result` as the loop-bodied evaluator did and calls the prologue again. The trace build's trampoline-step counter counts those applications.

### 1.3 Design goals: orchestration, reactions, and local opcodes

Koskari aims for an evaluator that is easy to picture as a **pipeline of
boxes**: clear event boundaries, generic chain behavior where it helps, and
room to add new control (for example a new stop reason or a hypothetical
debug interrupt) by **extending the same pattern** instead of threading special
cases through every opcode.

A useful summary of that intent:

| Layer | Owns |
| ----- | ---- |
| **Eval** (`eval.c`) | **Orchestration**: when to run post-opcode handling, how `KosOpResult` and suspension line up, ordering between unwind/pop/freeze and consumer delivery, `process_raise` / exception routing, transfer goal interaction with the loop. |
| **DynNodes** (`dynchain*.c`, kind helpers) | **Reactions**: what a particular node kind does when walked, unwound, or notified (e.g. `kos_dyn_return_into_top` for WIND/WITH, NEXT/FOREACH/YIELD_FROM delivery primitives). |
| **Opcodes** (`opcode/*.c`) | **Local stack and unwind steps**: pop/push operands, run chain unwinds by calling the **`kos_dyn_unwind_*`** walks directly (they return **`KosOpResult`**), and end in a **`RESULT_*`** macro: the continuing forms tail-call the next handler, the others tail-call the event's thread function, and a helper's **`KosOpResult`** answer is relayed into the same tail calls. Opcode sources go through the **`KosContext_*`** live-register accessors and helpers declared in **`eval.h`**; they do not use the remaining **`KosContext_*`** field macros (Python bridge, inject, flags) directly. |

The goal is **compartmentalization**: new behavior should touch the layers it
actually needs (a new opcode, a new cap on a node, or a new branch in eval’s
post-opcode pipeline), without forcing unrelated code to “learn” a new case.

Every iteration delivery (a for-each step's element, a next request's,
a yield-from delegate's, their ends and their failures) reaches the
resume the consumer's live frame carries and nothing else: there is no
receiving node and no finder. The FOREACH region owns the loop's
iterator (`dynchain/dyn_iter_node.c` sets and finishes its request),
the next instruction's resume owns its iterator, and yield-from's
delegate is its resume's state. WIND/WITH keep
the deliberately separate `kos_dyn_return_into_top` hook.

**Where we are not there yet (honest gaps):**

- **Large opcodes.** **YIELD_FROM** is a family of resume kinds over
  the delegate as the resume's state -- four drive kinds sharing one
  throw kind, five element kinds, the two closing kinds and the acquired
  kind -- but the stepping logic still lives in the opcode
  fragment.

- **CPS entries still bounce on two paths.** A resume tail-calls the
  next step when a value is in hand or a callee is installed (§8.2),
  but a value that still needs settling and a stepped source's cold
  start stage for the prologue and cost one prologue pass.

- **Result-kind inspection in dynchain.** The WITH, WIND, and walk code
  still branches on a helper's `KosOpResult` and returns it for the
  handler's relay to route; those transitions are one relay each,
  bounded and rare, and are left for a later tuning pass.

- **AWAIT** is intentionally **not** folded into the same control-reemit
  staging as RETURN/YIELD parent delivery; that keeps semantics stable but
  means “one pipeline for every suspend kind” is not a literal single path.

- **Exceptions** are centralized in `process_raise` (the unified RAISE
  ingress; see §4.1): post-opcode `PyErr`, prologue pending exceptions,
  revive-throw, and transfer goal step failures all converge on it. The
  **try/finally**, **WITH**, and unwind reactions it triggers still live in
  dynchain per node kind, which is the intended split.

These gaps are useful to track: they mark where future refactors should push
**policy toward eval** and **reactions toward dynchain**, without pretending
the codebase is already uniform end-to-end.

### 1.4 KosContext_* API (eval-facing glue)

Eval and opcodes share the running **`KosContext *ctx`**; the eval-facing operations on it are named **`KosContext_*`**. Notable entry points:

- **`kos_dyn_unwind_*` walks** -- the eval loop calls the dynamic-chain unwind walks directly (no dispatcher): **`kos_dyn_unwind_return`** (RETURN), **`kos_dyn_unwind_to_node`** (targeted unwind), **`kos_dyn_unwind_to_loop`** (BREAK/CONTINUE), and **`kos_dyn_unwind_raise`** (local raise). All return **`KosOpResult`**. Declared in **`dynchain.h`**, implemented in **`dynchain/dyn_walk.c`**. A yield is not an unwind: **`kos_dyn_yield_gen`** locates the GEN the running frame's yield suspends and **`kos_dyn_gen_freeze`** detaches the span above it with its open extents intact, after a span holding a dyn-wind or a dyn-with (a `KOS_DYN_CAP_WINDS` node that is not an `EFFECT`) has had each of them left (§5.7, §6.6).
- **Transfer goals** -- **`kos_xfer_goal_push`**, **`kos_xfer_goal_abandon_all`**, **`kos_xfer_goal_drive`**, **`kos_xfer_goal_waits_on`** (`xfer_goal.h`); the active goal is **`KosContext_GOAL(ctx)`**.
- **A return into a pending extent** -- **`kos_dyn_return_into_top`** (a returning thunk, `__enter__`, or `__exit__` returns into the WIND or WITH at dyn_top, which finishes its enter or leave and is unlinked after a leave) and **`KosEval_ResumeReturn`** (resumes a return the unlink handed back).
- **Opcode-visible flags** -- **`KosContext_MarkSuspendedNotRunning`**, **`MarkDeadAfterReturn`**.
- **Globals / throw / iteration** -- **`KosContext_GlobalsNamespace`**, **`KosContext_ThrowAtYield`** (a throw delivered at a generator's yield: a frame whose resume kind names a throw kind gets that kind set and the exception staged, unchained, as its delivery for the delegate, a GeneratorExit included, with which the throw kind closes the delegate; any other frame gets it raised at the yield by **`KosContext_RaiseThrownAtYield`**: chained through `KosExc_RaiseChained` when the generator's span holds a handled exception of its own (`kos_dyn_span_handles`: a TRY or FINALLY handling, between dyn_top and the span's GEN), and raised unchained otherwise, since a flattened generator shares the thread's handled exception with its consumer and CPython chains a throw to the generator's own only), **`kos_iter_fetch(ctx, req, keep, &out)`** (the next element of a request's iterator by its kind: `tp_iternext`, the provider suite, or the eager `__anext__` step; `keep` asks for the value of a sync end), **`KosContext_SendResumeRequest`** / **`KosContext_ThrowResumeRequest`** / **`KosContext_CloseResumeRequest`** (a send, a throw and a close into a request's iterator of any kind, routed to a resume as a next request is), **`KosContext_EagerStepAwaitable`** (first eager **`__await__`/`send(None)`** step for awaitables; used from AWAIT plumbing and **`YIELD_FROM`**).
- **Suspension / Python bridge** (`eval.h`) -- **`KosContext_SetSuspensionEvent`**, **`KosContext_ClearSuspensionEvent`**, **`KosContext_SuspensionEvent`**; **`KosContext_PythonAwaitClearIter` / `PythonAwaitIter`** (the iterator is stored by `KosContext_EagerStepAwaitable`); **`KosContext_PythonResumeSet`**, and `KosContext_PythonResumeTake` (static in `eval/eval_chain.c`).

### 1.5 Live registers on `KosContext` (`frame`, `block`, `namespace`)

These fields hold the live frame, operand-segment slot, and namespace for opcode hot paths. Each fact is answered by per-node state rather than a chain walk: the top node's segment (region kinds always own one), the top node's `ns` (the namespace owned fill), and -- on frame pops -- the popped frame's `back_frame` unwind cache.

| Mechanism | Role |
| --------- | ---- |
| **`kos_dyn_resync_after_push(ctx, new_node)`** | O(1) update after a single-node push: frame nodes replace all live fields; other nodes update only what they carry. Stamps the pushed node's unwind caches (segment `back` = displaced owning slot; frames also record `back_frame` = displaced frame). |
| **`kos_dyn_resync_after_pop(ctx, removed, new_top)`** | O(1) update after `kos_dyn_commit_dyn_top` pops a single head: block from the removed segment's `back` (or the surviving owner), namespace read from the survivor's `ns`, frame from `back_frame`. Every build trusts the cache model and fails fast on violation; the one walk is the namespace when the survivor carries none and the dying node held the live one (counted as `retarget_walk_fallback`). |
| **`kos_dyn_resync_chain(ctx)`** | Full walk from **`dyn_top`** when incremental retarget does not apply (splices, a gen freeze or install whose recorded registers do not apply, `koskari_eval` entry). A continuation's copy is attached without it: its clone carries its own links and registers (§6.2). A transfer's restore needs none either: each segment goes into the slot its node already had, and the live frame's pcs are written into the registers. Finishes by **restamping** the contiguous unstamped prefix at the top of the chain -- a spliced span arrives with cleared caches, a frozen GEN span with only its bottom frame's rewritten -- so subsequent pops stay O(1). |

Optional **`KOS_DEBUG_PATCH_DYN_CACHES`**: cross-check every cache answer (push retarget vs full rebuild; pop-side caches vs the walk) and raise on drift.

The coroutine step outside the bytecode loop (**`coro.c`**, `coroutine_step`) holds a **`KosContext *`** on the **`KosCoroutine`** object and call the same Python-bridge helpers as **`revive_await`** on it.

### 1.6 GIL cooperation and signal polling

Long-running Koskari code must yield the GIL when CPython has asked this
thread to drop it, and must honor pending signals (for example **Ctrl-C**
/ **KeyboardInterrupt**). The evaluator does what CPython's own loop
does: it tests the interpreter's **eval breaker**, the word CPython sets
when another thread wants the GIL or a signal is pending, and it tests it
at the same kinds of places, the points that close a cycle. A threaded
chain never returns between instructions, so the breaker's address lives
on **`KosContext`** where every step can reach it.

| Mechanism | Role |
| --------- | ---- |
| **`KosContext.breaker`** | The address of this thread's eval breaker, set at each eval by **`KosContext_EvalEnter`** from the thread state (located by **`koskari_eval_breaker_locate_tstate`**, `compat.h`). The address is stable for an eval: the thread and the interpreter cannot change under it. |
| **`KOS_EVAL_BREAKER_UP(ctx)`** | One load and one branch: `(*breaker & KOS_BREAKER_MASK) != 0`. The test every cooperation point makes. |
| **`kos_eval_poll(ctx, insn, val)`** | The breaker service, a thread function: yields the GIL when a drop is requested, runs the pending calls, then threads on at `ctx->pc`, or tails into the prologue when the poll raised a signal. `kos_eval_poll_now` is the same poll as a plain call, for the prologue's own passes. |
| **`RESULT_NEXT_POLL(ctx)`** | The cooperation point for an opcode: thread on to `ctx->pc`, unless the breaker is up, in which case tail into **`kos_eval_poll`**, which threads from the same pc. |
| **`kos_call_installed(ctx)`** | The cooperation point for a frame install in the call core: **`EVAL_NORMAL`**, or **`EVAL_POLL`** when the breaker is up, which the handler's `RESULT_RELAY` turns into the tail call into `kos_eval_poll` before the callee's first instruction. |
| **`RESUME_HOP`** | The cooperation point between CPS resumes (§8.2): stages the delivery through `DISPATCH` when the breaker is up, which tails into the prologue, whose head polls before it delivers. |
| **`koskari_gil_drop_requested()`** | Whether the breaker's GIL-drop request is set (`compat.h`); **0** on free-threaded builds. |
| **`Py_BEGIN_ALLOW_THREADS` / `Py_END_ALLOW_THREADS`** | Paired release in the poll when a drop is requested. No interval check: CPython sets the request only after its own switch interval has elapsed for a waiting thread, so a request found up is exactly when CPython's loop would yield. |
| **`Py_MakePendingCalls()`** | Runs on every poll, after the GIL block: the public entry that runs the interpreter's own signal handling, which is what clears the breaker's signal input (`PyErr_CheckSignals` alone leaves it up). On 3.12+ the poll then calls `PyErr_CheckSignals()` when no error is pending, which is where a scheduled collection runs. |

**Cooperation points**

Any unbounded run of steps passes through one of these;
`KOS_THREAD_NEXT` itself is a bare fetch and tail call. A transfer goal
that installed a frame threads into it only while the breaker is down,
and otherwise leaves it to the prologue (`goal_run_answer`).

| Point | Where | Why it is enough |
| ----- | ----- | ---------------- |
| **`CONTINUE`** | `opcode/CONTINUE.c`, after the unwind resolves the target | The back-edge of every compiled loop: `while` and `for-each` bodies end in `CONTINUE 1`; conditionals and exception forms emit forward jumps only. `BREAK` leaves the loop and needs nothing. |
| **`MATCH_APPEND`** | `opcode/MATCH_APPEND.c` | A matcher REPEAT's back-edge is a plain `JUMP` to the pass head, and every pass that goes on appends its value with `MATCH_APPEND` just before it, once per pass. |
| **Frame install** | The install arms of the call core (`kos_call_invoke_impl`, `kos_call_invoke_self_steal`, §7.6) | Covers every CALL and TAIL_CALL opcode from one place. An `AWAIT` of a fresh coroutine installs its frame outside the call core and polls for itself (`coroutine_await_resume`, `coro.c`); a tail-recursive loop has no `CONTINUE`. Python callables are not checked: Python polls inside its own frames and a C call cannot be interrupted. |
| **Resume hop** | `RESUME_HOP` in `eval.h` | A filter rejecting every element, or a map over an infinite source, runs resume to resume with no instruction between. |
| **Prologue entry** | The head of `kos_eval_prologue`, and each further pass of its loop | Plan transfers, continuation replays, raise walks, staged deliveries, and a resume hop that found the breaker up all tail into the prologue; it polls before the pass delivers, so a staged delivery never runs ahead of a pending signal, and a pass that goes round again polls in place, so a chain of resume hops inside one entry cannot spin without polling. |

A straight line with no cooperation point in it runs to its end, and the
signal is taken at the next point after it.

**The breaker and CPython layout**

The word is interpreter-private, replicated per version in the compat
headers; the evaluator never sees a layout.

| CPython | Shape (`compat_3*.h`) | Mask |
| ------- | --------------------- | ---- |
| **3.13+** | `KOS_BREAKER_WORD(tstate)`: a bit set on the thread state (`pycore_ceval.h`) | GIL drop request (bit 0), signals pending (bit 1), pending calls (bit 2), async exception (bit 3) and GC scheduled (bit 4) are serviced; pending calls run on the main thread only, and off it the bit stays up until Python's loop drains the queue. The stop request and the bits above it are masked out. |
| **3.9–3.12** | `KOS_CEVAL_STATE(interp)`: the interpreter's ceval state, whose `eval_breaker` is one aggregate int with `gil_drop_request` beside it | Tested whole. |
| **`Py_GIL_DISABLED`** | The 3.13+ shape; the GIL bit is never set | Signals still work. |
| **Unmapped version** | `koskari_breaker_always`, a word that always reads up | Every cooperation point polls and every poll yields the GIL: correct, and slow only until the layout is mapped. |

**Poll-site sequence** (`kos_eval_poll` in `eval.c`):

```mermaid
flowchart TD
    poll["kos_eval_poll"]
    drop{"koskari_gil_drop_requested()?"}
    gil["Py_BEGIN_ALLOW_THREADS<br/>Py_END_ALLOW_THREADS"]
    sig["Py_MakePendingCalls()<br/>PyErr_CheckSignals() on 3.12+"]
    asx["koskari_async_exc_take()<br/>PyErr_SetNone, unless raised"]
    raised{"PyErr_Occurred()?"}
    pro["tail: kos_eval_prologue<br/>pending PyErr → process_raise"]
    dispatch["KOS_THREAD_NEXT<br/>→ code[pc]->fn"]

    poll --> drop
    drop -->|yes| gil --> sig
    drop -->|no| sig
    sig --> asx --> raised
    raised -->|yes| pro
    raised -->|no| dispatch
```

A signal raised at the poll is taken by the prologue's pending-exception
step, which drops any staged delivery before the raise walk (§2.3). Tests
in `tests/reproducers/test_signal_poll.py` arm SIGINT from inside running
Koskari code and catch it there across a counting loop, deep recursion,
two native filters looping resume to resume, and a straight line followed
by a loop.

---

## 2. Phase Detail Diagrams

### 2.1 Phase 1: Entry and Revive

**eval_phase_entry** chooses the initial `KosEvalMode` (`NORMAL` or `EXCEPTION`; there is no transfer mode, an active goal is processed by Phase 2 whatever the mode):

```mermaid
flowchart TD
    entry["eval_phase_entry"]
    send_check{"send/throw<br/>all NULL?"}
    raise_xyz["by suspension tag: NONE → NORMAL;<br/>AWAIT → NORMAL when an await iterator is stored,<br/>else revive_await(Py_None);<br/>YIELD → revive_yield(Py_None)"]
    revive_xyz["YIELD → revive_yield;<br/>WIND → the winding goal takes the send or the throw<br/>(kos_xfer_goal_take_entry);<br/>AWAIT or NONE → revive_await<br/>→ EXCEPTION or NORMAL"]
    settle["revive_await: value on the block,<br/>kos_dyn_return_into_top when a WIND/WITH<br/>call was the awaiter"]

    entry --> send_check
    send_check -->|yes| raise_xyz
    send_check -->|no| revive_xyz
    revive_xyz --> settle
```

**Revive paths:**
- **Return into a node at revive**: when the awaited call belonged to a WIND thunk or a WITH `__enter__`/`__exit__`, `revive_await` leaves the value on the block and calls **`kos_dyn_return_into_top`**; a finished leave unlinks the node, and a return the node was holding comes back as a `KOS_OB_RETURN` obligation that `eval_phase_entry` resumes through **`KosEval_ResumeReturn`** once the mode is chosen.
- **revive_await / revive_yield**: If `throw_exc` and `revive_yield`: a frame waiting on a resume whose kind names a throw kind takes the exception, unchained, as that throw kind's delivery, a GeneratorExit included (`KosContext_ThrowAtYield`, `KOS_MODE_NORMAL`); otherwise the same call raises it at the yield chained to the generator's own handled exception when its span holds one (`KosContext_RaiseThrownAtYield`), unchained otherwise, `KOS_MODE_EXCEPTION`. The flattened throw (`agen_iter_throw`) primes the exception unchained and `agen_iter_drive` delivers it through the same call once the span is installed. A delegated throw whose delegate raises comes back through the yield-from throw kinds, which raise the failure again at the delegating generator's yield by the same rule (`yf_thrown_back`), as CPython resumes the delegating generator with it; a delegated send that fails propagates as raised. If `throw_exc` and `revive_await` with **`KosContext_PythonAwaitIter(ctx)`** set → the normalized exception is thrown into the iterator first (`kos_iter_throw(iter, exc, &result)`; same idea as `coroutine_throw` when waiting on a Python await iterator): on `StopIteration`, the await completes and the normal inject/send path runs; on non-NULL `throw` result, `revive_await` returns `EVAL_AWAIT(val)` and `eval_phase_entry` re-suspends; if there is no iterator, or `throw` leaves another error, `KOS_MODE_EXCEPTION`. If no `throw_exc`, `revive_await` consumes **`KosContext_PythonResumeTake`** (or **`send_val`**) and pushes it onto the stack when non-NULL, or stages it in the pending slot when the frame is waiting on a resume, then returns `EVAL_NORMAL()`. `revive_yield` does the same for a sent value: a frame waiting on a resume took no install placeholder and takes the value through the slot. YIELD_FROM uses these same revive paths (the resume set on it is the send or the await one); there is no separate `revive_yield_from` or `KOS_SUSP_YIELD_FROM`.
  - From the caller's perspective, both plain `YIELD` and `YIELD_FROM` suspensions surface as the same receiver kinds (`KOS_RES_YIELD` or `KOS_RES_AWAIT`), so resume routing is identical.

**Mode dispatch outcomes:**
- `EVAL_AWAIT` re-suspend (after `throw` into the stored Python await iterator yielded again) → **`KosContext_SetSuspensionEvent(ctx, KOS_SUSP_AWAIT)`**, **`KosContext_MarkSuspendedNotRunning(ctx)`**, return `EVAL_AWAIT(val)`.
- `KOS_MODE_EXCEPTION` → `process_raise` (unified RAISE ingress: continuation-apply interception, goal abandon, `kos_dyn_unwind_raise`); on REPROLOGUE, or RESUME for the live frame's resume, → continue in NORMAL mode; otherwise return the terminal result (`EVAL_AWAIT`, `EVAL_RAISE`, or `EVAL_FATAL`).

### 2.2 Phase 2: Transfer Goal Processing

**eval_phase_transfer** runs **`kos_eval_drain_goal`** (`eval/eval_chain.c`), which processes the active goal through **`kos_xfer_goal_drive`** and routes its answer. The same drain runs at every prologue re-entry (§8.2), so a goal waiting on a thunk resumes as soon as that thunk's frame is gone. Two sites run a waiting goal without a prologue pass (§6.2, "Threading").

```mermaid
flowchart TD
    start["kos_eval_drain_goal(ctx)"]
    drive["kos_xfer_goal_drive(ctx)"]
    kind{"result?"}
    normal["NORMAL: no goal, or waiting<br/>on a thunk / awaitable"]
    repro["REPROLOGUE: a leave or enter<br/>installed a frame; run it"]
    await_["AWAIT: eval_event_await"]
    raise_["RAISE: process_raise<br/>(boundary raise returned as it stands)"]
    yield_["YIELD: a yield's last winder is left;<br/>eval_goal_yielded rests the span and presents the value"]
    frame_check{"FRAME(ctx)?"}
    ret_none["EVAL_RETURN(None)"]

    start --> drive --> kind
    kind -->|NORMAL| normal --> frame_check
    kind -->|REPROLOGUE| repro
    kind -->|AWAIT| await_
    kind -->|RAISE| raise_
    kind -->|YIELD| yield_
    frame_check -->|NULL| ret_none
    frame_check -->|non-NULL| loop_next["continue to dispatch"]
```

A goal records where control is going and never what to do: the goal step re-derives its next action from the live chain on every pass (§6). A leave or enter that hands control to a thunk frame or an awaitable leaves the goal waiting on that node with `dyn_top` as it was; the goal step does nothing until `dyn_top` is that node again, which means the thunk's frame came and went. Goals nest: a continuation called from inside a thunk pushes an inner goal while the outer keeps waiting, and the goal step retires into the outer when the inner delivers. A goal's ATTACHING frees each outer goal whose waited-on node its LEAVING unlinked, and every outer goal when its seam is NULL.

**Failed transfer:** a step that raises enters **`process_raise`** (the unified RAISE ingress), which frees the goals not waiting on a live thunk (`kos_xfer_goal_abandon_stepping`; a goal whose thunk is still above its node stays, and the walk frees it through `kos_xfer_goal_thunk_died` if it unlinks that node) and runs **`kos_dyn_unwind_raise`** on the chain as the goal step left it; there is no rollback to the invoke site. `EVAL_REPROLOGUE` continues when a handler applies, `EVAL_AWAIT` when the unwind suspended (tagged for the caller of `koskari_eval`), `EVAL_RAISE` / `EVAL_FATAL` otherwise. The walk answers `EVAL_RESUME(NULL)` when the live frame has a resume set, at entry and after every pop that reveals one, which is how a failed delivery reaches its consumer (§8.2). The one non-ingress carve-out is a foreign cc-unwind's boundary raise: its delivery prepares it with `kos_eval_prepare_boundary_raise`, which sets `ctx->terminal`, and the drain and `kos_eval_goal_thread` return a RAISE with `terminal` set as it stands (§4.1). Nothing else in a goal drive sets `terminal`.

### 2.3 Phase 3: Pending Exception Check

On each pass of the **prologue** (`kos_eval_prologue`), after the
staged-delivery bounce (§8.2), a pending exception is first offered to
the live frame's resume: a frame with one set, bytecode or code-less,
and no goal in play, takes the exception as a NULL delivery through
the prologue's delivery step (`KOS_PROLOGUE_DELIVER` over
`eval_step_resume_take`, §8.2). Only past that does the prologue's
pending-exception step call `process_raise` for `PyErr_Occurred()`
(opcode failure, continuation apply, async exception, etc.);
`process_raise` drops any staged delivery first, since the frame it was
staged for may be popped or replaced. The same step takes a pending
interrupt after **`Py_MakePendingCalls()`** in a poll (see §1.6).

The offer sits ahead of the pending-exception step because that step
runs `process_raise`, which would unwind past the frame whose consumer
is waiting for the failure. A goal in play is routed past the offer
and through the step below, whose `process_raise` abandons the goals
not waiting on a live thunk and whose walk then answers RESUME, relayed to the resume, so a transfer reaches abandon first and the resume
still takes the failure.

```mermaid
flowchart TD
    pyerr{"PyErr_Occurred()?"}
    cont["EVAL_NORMAL() -- continue"]
    process["process_raise(ctx)"]
    raise_check{"result?"}
    resume["tail: kos_eval_resume_live"]
    repro["another prologue pass"]
    stop["returned as it stands"]

    pyerr -->|No| cont
    pyerr -->|Yes| process
    process --> raise_check
    raise_check -->|KOS_RES_RESUME| resume
    raise_check -->|KOS_RES_REPROLOGUE| repro
    raise_check -->|"RAISE / AWAIT (tagged by process_raise) / FATAL"| stop
```

### 2.4 Phase 4: Prepare next instruction

Each instruction is a **`KosOp`**, `{ KosThreadFn fn; uint16_t op, arg,
cache, pc; union { PyObject *obj; KosOp *target; KosExtra *row; } u;
KosCacheSlot *slot; }` (32 bytes on LP64, two to a cache line): the
handler that executes it beside its decoded fields, its resolved operand,
and its cache slot. `fn` is resolved from **`kos_op_handlers[]`** (the table `eval.c`
emits from `opcodes.incl`) at finalize in the block's writable window,
and, like the cache index, is regenerated on every load and never
serialized; soften emits only `(op, arg)`.

**`KOS_EVAL_PREPARE_NEXT_INSN`** (macro in `eval.c`) sets a local **`KosOp *insn`** to the record `ctx->pc` points at, sets `acting_pc` to it, and advances `pc` to the record after it. It assumes a valid frame, in-range `pc`, and valid bytecode; every code object ends in a `THEEND` barrier, so no per-instruction bounds check is needed (the `ctx->pc` null check is a `KOS_EVAL_SAFETYNET` guard). The prologue runs it once to enter a chain. Inside a chain a handler threads through **`KOS_THREAD_AT(ctx, next)`** (`eval.h`), a bare tail call of the record's `fn`; the live `acting_pc` and `pc` are set by the handler itself, through **`KOS_SYNC_PC(ctx, insn)`** at its head, from its own record's `pc` field (the sync rule, below). A straight-line tail steps to `insn + 1`, its own record plus one; a jump goes through the record's resolved `target`; a tail after a frame change or a stored pc threads into the record `ctx->pc` points at (**`KOS_THREAD_NEXT`**). A frame holds its `pc` and `acting_pc` as `KosOp *` records: `KosContext_LoadFrame` copies them into the live registers and `KosContext_FlushLiveRegsToFrame` stores them back.

Opcode handlers have the **`KosThreadFn`** prototype: `op_NAME(KosContext *ctx, void *insn, PyObject *kos_op_delivery_)`, declared through **`KOS_OP_HANDLER`**; `insn` is the handler's own instruction (read through `KosOp_ARG` / `KosOp_SLOT`) and the third parameter is unused by an opcode. **`ctx`** carries the live **`frame`**, operand-stack **`block`**, **`namespace`**, and **`pc`** / **`acting_pc`** registers, kept aligned with the chain via **`kos_dyn_resync_after_push`** / **`kos_dyn_commit_dyn_top`** / **`kos_dyn_resync_chain`** as summarized in section 1.5 above.

`POP_WITH` sets `pc` back to its own record when `__exit__` suspends on an awaitable; at the revive's return into the node (`kos_dyn_return_into_top`) the WITH sets `pc` to its `resume_pc`, past the opcode, and the node is unlinked. A leave a transfer or a yield runs never moves the pc: the goal's return into the node passes `KOS_XFER_EVENT_TRANSFER`, for which the WITH leaves the pc alone, so a frame kept for a continuation stays where it stood.

#### 2.4.1 Provider stepping (NEXT / ITER_NEXT / YIELD_FROM)

A **KosIter provider** (a type whose `kos_iter` suite carries `ki_step`;
`evaluated.h`) is stepped **inside** the same **`koskari_eval`**
invocation -- no intermediary coroutine objects. Every step chooses
among the iterator kinds: a KosIter provider goes through
its `ki_step` slot, which may install frames on the chain; a plain
sync iterator goes through `tp_iternext`; a python async iterator has
its `__anext__` coroutine created and immediately advanced one send,
so a coroutine that finishes without suspending completes right here;
a class whose `__next__` or `__anext__` is a Koskari callable has the
method called in the running evaluator, its frame installed over the
stepping frame and returning into the resume that frame sets, and
never through its slot. The method is
found on the type at the site (`kos_instance_iter_target`); a static
type answers on its flags with no lookup, and no class is marked.
The sites that step:

- `ITER_NEXT` and its fused twins step the innermost FOREACH region's
  **`KosIterRequest`** (`{iter, islots, send, kind, type_version}`, held
  in the FOREACH node arm; the kind is set by
  `kos_dyn_iter_request_set_iter`, and again by a step that finds the
  version of the iterator's type changed) through
  **`KOS_ITER_STEP`**, the threaded step the handler expands: the
  fetch, then each outcome threaded to its destination, an element in
  hand finished and delivered by the handler itself, the end in hand
  finishing the request and threading to the else target, a deferred
  element reaching the step resume set on the loop's frame.
- The next instructions (`OBJECT_NEXT`, `VAR_NEXT`, `FAST_NEXT`) make
  a next request with the resume set on the frame owning the iterator
  as its state; the arity picks the kind, and a default stays on the
  operand stack under the halt. Each is a prologue over two cache
  slots (the next family, `eval/eval_electors.c`). The generic body
  classifies the iterator into a stack record and continues as
  **`KosContext_NextResumeRequest(ctx, req, kind, state)`**, the form a
  site with a kind in hand calls directly, and has the site remember
  the iterator's type with what was decided for it. An elected body
  skips the classification while the type is the one remembered: the
  provider body reads the suite off a type of ours, the slotted body
  calls a static python sync iterator's `tp_iternext` and pushes the
  element with no request, and the site body
  (**`KosContext_NextResumeSite`**) is passed the kind its elector slot
  keeps, and takes a class's method, when there is one, and how to call
  it (`KosMethodCall`) from the method slot. A native with no site
  classifies its iterator and uses **`KosContext_NextResumeRequest`**,
  or **`KosContext_NextResume(ctx, iter, kind, state)`** for the two in
  one.
- The for-each step instructions carry one method slot. The loop's
  kind lives on its FOREACH node; the slot is where the fetch
  remembers a class iterator's Koskari method between steps.
- The send, throw and close instructions (`OBJECT_SEND`,
  `OBJECT_THROW`, `OBJECT_CLOSE`) make their requests the same way,
  from the instruction's own frame with the iterator as the resume's
  owned state: **`KosContext_SendResumeRequest`** (a next whose record
  carries a sent value), **`KosContext_ThrowResumeRequest`**, and
  **`KosContext_CloseResumeRequest`**. Send and throw use the next
  kind, so the element is pushed and the end raises StopIteration as
  it arrived; close has two kinds of its own, one reading a provider's
  answer to the GeneratorExit and one reading a python iterator's
  close, each pushing None.
- The same verbs called as values (`iter-next`, `iter-send`,
  `iter-throw`, `iter-close`, native functions in `iterate.c`) and
  `send`, `throw`, `close` and `__next__` called by name on the Python
  iterator (native methods) make those requests from a native frame:
  the install puts the frame on the calling chain with an entry kind
  as its resume and the iterator as that resume's state, delivers what
  the call carries, and the entry makes the request with a finishing
  kind that returns from the frame (`eval/eval_iter.c`).
- `YIELD_FROM` steps its delegate from its drive kind, the delegate
  being the resume's state (§8.2): in hand through the type's send or
  next slot for a python generator or sync iterator, through its suite
  for a provider, and for every other delegate by a send, throw or
  close request made on the delegating frame.
- The instructions that take an iterable whole (the UNPACK family, the
  star calls, the splices, `COMBINE_ARGS`, `BUILD_LIST_EXTEND`) and
  `apply` hand an operand whose steps may be Koskari code
  (`kos_collect_wanted`) to the collector (`eval/eval_iter.c`): one
  next request per element on the frame that wants the sequence, the
  record (`KosCollect`) being the resume's state. At the end the tuple
  goes to the record's finish, or replaces the operand in its stack
  slot with the instruction threaded into again. An iterator whose type
  is a heap type is stepped through the instruction's last cache slot, a
  method slot that keeps the step method for the type and version
  (`collect_class_request`); `apply` has no site and looks it up each
  time.
- `send`, `throw` and `close` called by name on an
  unstarted step awaitable (native methods, `iterate.c`) spend the
  awaitable and make its next or throw request from the native frame,
  with a finishing kind that answers in the coroutine protocol:
  StopIteration carrying the element, StopAsyncIteration at the end.
  `close` hops to the close entry of any iterator.

A fetch is **`kos_iter_fetch_at(ctx, req, slot, site, keep, &out)`**, keyed by
`req->kind`, the site's method slot serving the instance kinds
(**`kos_iter_fetch(ctx, req, keep, &out)`** for a caller with no site); a site
without a request sets one on the way in (`kos_iter_request_set_next`).
Its status:

- **DELIVERED** / **EXHAUSTED** -- the element (or the end of the
  iteration) is in hand and the opcode completes immediately.
- **CONTINUES** -- the provider put runnable work on the chain: a
  generator's `ki_step` re-attached its suspended frames via
  `kos_dyn_gen_install`, a resume-carrying step frame (§8.2) was
  pushed, or an invoke was grafted whose return is itself the next
  element. The consumer's frame carries the resume that will take the
  outcome. After CONTINUES the opcode continues: if the now-current
  frame has bytecode and is not waiting on a resume
  (`kos_frame_threads`), the chain threads into it directly; a
  bytecode frame whose yield-from delegation is in flight is handed to
  that resume by tail call (`kos_iter_installed`), and a code-less
  resume frame re-enters the prologue, whose delivery step runs its
  resume. A generator installed only up to its outermost winder
  leaves no frame live: the for-each and yield-from steps run its
  winding goal (`kos_xfer_goal_run_pushed`), and `kos_iter_installed`
  leaves it to the prologue's drain (§6.6).
- **EXIT** -- a python async step suspended: the opcode returns
  `EVAL_AWAIT` with the suspended awaitable's payload, and when the
  awaited value arrives at revive it IS the element, staged for the
  consumer frame's resume.

A send and a throw reach an iterator by its kind as a fetch does. A
provider takes both through its suite (`ki_step` with the sent value,
`ki_throw`). A python iterator takes them through the methods its
protocol names: `send`, `throw` and `close` for a sync one, `asend`,
`athrow` and `aclose` for an async one, whose awaitable is stepped
once eagerly as the `__anext__` one is and so answers DELIVERED, EXIT
or EXHAUSTED like a fetch. A sent None is a fetch for every kind. A
python iterator with no method for a sent value raises TypeError at
the caller; one with no `throw` gets the exception raised at the
caller; one with no `close` is left as it is. A python sync
generator's return value rides the EXHAUSTED status and is carried by
the StopIteration that reaches the resume. `kos_iter_fetch` itself is
not changed by any of this: the for-each step pays nothing for it.

The **same** running **`ctx`** passed into the opcode is forwarded through
`Next` into `ki_step`, so a generator install refreshes the running
context's live registers. Python callers (the adapters in `iterate.c`)
run `KosContext_EvalEnter` on the adapter's context, enter the same
`ki_step` with it, and run `KosContext_EvalExit` after.

Every later delivery back to the waiting opcode reaches the resume
its frame carries (§2.6), whether the value arrived as a generator's
yield, a generator's return (end of iteration), the return of a
grafted invoke, or an awaited result at revive. The resume finishes
the provider's step: the for-each step resume finishes the region's
request, the next resume finishes the iterator it owns, and
yield-from's element kinds finish their delegate.

### 2.5 Phase 5: Opcode Dispatch

```mermaid
flowchart LR
    pro["kos_eval_prologue: code[pc]->fn(ctx, insn, NULL)"]
    handler["op_XXX"]
    next["RESULT_NEXT / PUSH / STEAL: insn + 1<br/>RESULT_JUMP_AT: the target record<br/>RESULT_CONTINUE / RELAY: from ctx->pc<br/>→ musttail next->fn"]
    trip["cooperation point (CONTINUE, a frame install,<br/>a resume hop) with the breaker up:<br/>tail into kos_eval_poll, or stage and tail into the prologue"]
    event["RESULT_RAISE / RETURN / AWAIT, a RELAY of RAISE / RETURN /<br/>YIELD / AWAIT / CONTROL_RETURNED / REPROLOGUE:<br/>tail into the event's thread function"]
    fatal["RESULT_FAIL: return EVAL_FATAL"]

    pro --> handler
    handler -->|continues| next --> handler
    handler -.->|breaker up| trip
    handler -->|events| event
    event -->|threads on| handler
    handler -->|fault| fatal
```

A handler ends in one of the **`RESULT_*`** macros (`eval.h`):

| Macro | Does |
|-------|------|
| `RESULT_NEXT(ctx)` | Continue at `insn + 1`, the handler's own record plus one: `KOS_THREAD_AT`. For a handler that left the frame and the pc alone. |
| `RESULT_CONTINUE(ctx)` | Continue at the record `ctx->pc` points at: `KOS_THREAD_NEXT`. For a tail after a callee install, a return to a parent, or a stored pc. |
| `RESULT_JUMP_AT(ctx, target)` | Continue at a resolved target record (`KosOp_TARGET`, or a row's `KosExtra_TARGET`). |
| `RESULT_PUSH(ctx, val)` | Push a borrowed value, then continue; a failed push leaves the value with the caller. |
| `RESULT_STEAL(ctx, val)` | Push an owned value (consumed on failure too; NULL raises), then continue. |
| `RESULT_RELAY(ctx, r)` | End with a helper's result: NORMAL and DISPATCH continue at `ctx->pc` (a callee's first instruction after an install, the next instruction after a push); POLL tails into `kos_eval_poll`; RAISE, AWAIT, RETURN, YIELD and CONTROL_RETURNED tail into their event's thread function; REPROLOGUE tails into the prologue; FATAL returns. Used by the call handlers, AWAIT, BREAK, POP_FINALLY, SHIFT and ABORT. |
| `RESULT_RAISE()` | Tail into `kos_eval_raise`, the raise walk; `PyErr` is set. For a handler that synced at its head. |
| `RESULT_RAISE_AT(ctx, insn)` | `KOS_SYNC_PC` from the handler's record, then the same tail. For a handler that did not sync; `RESULT_PUSH` and `RESULT_STEAL` raise this way. |
| `RESULT_RETURN(ctx, val)` / `RESULT_AWAIT(ctx, val)` | Tail into `kos_return_deliver` / `kos_eval_await` with the owned value. |
| `RESULT_FAIL()` | Return `EVAL_FATAL`: the one crossing back to `koskari_eval` a handler makes itself. |

**`KOS_THREAD_AT`** and **`KOS_THREAD_NEXT`** are bare fetches and tail
calls. The macros read the handler's own record through the name `insn`,
which `KOS_OP_HANDLER` and `KOS_ELECTOR` declare.

**The sync rule.** The dispatch tail stores nothing: `ctx->acting_pc`
and `ctx->pc` are set by the handler, with `KOS_SYNC_PC(ctx, insn)` as
its first statement, and are stale while a handler that skips it runs.
The fields are read by a frame install or return, a yield or await, an
extent push or pop that records a resume pc, a continuation capture or
transfer, the breaker poll, the raise walk, the frame flush
(`KosContext_FlushLiveRegsToFrame`) and the end-of-code bounds
reporter. A handler that can reach any of those while it runs syncs at
its head. A handler that hands `ctx` to nothing but a stack push, pop,
drop or duplicate, or a namespace slot read or store, skips the sync,
and every raise it makes goes through `RESULT_RAISE_AT`, which syncs
first; a Python callback it runs that re-enters Koskari does so on its
own context and never reads this one's pc. As applied: the no-sync set
is FAST, FAST2, FAST3, FAST4, CONST, CONST2, CONST3, CONST4,
FAST_STORE, POP, DUP, JUMP, JUMP_FALSE, JUMP_TRUE, NOOP, LABEL,
POSITION, MATCH_FITS, MATCH_LOAD, MATCH_MIN, the elector dispatch
handlers (a cache-slot read and a tail call into the elected body),
the matcher handlers that tail-call their body in `eval_match.c`, and
the elected int, float and comparison bodies in `eval_electors.c`, the
attribute in-place ones among them. CHECK_COMPARE_FAST and FAST_ATTR
sync below their borrowed arm, ahead of the owned path, as the elected
send bodies sync below their guard. Every other handler, elector body
and matcher body syncs at its head. The rule admits more: any handler whose helpers reach none
of the readers can be moved to the no-sync set once its raise sites,
including a helper result relayed through `RESULT_RELAY`, sync on the
error path. The cooperation
points (§1.6) are the handlers that close a cycle: `CONTINUE` ends in
**`RESULT_NEXT_POLL`**, which tails into **`kos_eval_poll`** instead of
threading when the eval breaker is up, and the poll threads again from
`ctx->pc`. Every continuing step is a musttail, so the C
stack stays constant across a chain of any length, and any `Py_DECREF` a
handler owes runs before its `RESULT_*` macro. The handler's own frame is
gone once the tail call happens.

### 2.6 Phase 6: the events

Each result kind has a centralized event helper, and a thread function
that wraps it and is reached by tail call from the chain: `kos_eval_raise`
(process_raise), `kos_yield_deliver` (eval_event_yield), `kos_eval_await`
(eval_event_await), `kos_return_deliver` (eval_event_return after its
own plain arms), `kos_eval_control_returned` (the hook). The return and
control-returned functions thread on when the event leaves a plain frame
current (DISPATCH); the raise, return and yield functions tail into
`kos_eval_resume_live` on RESUME; all tail into the prologue on
REPROLOGUE and return a boundary otherwise, marking
`KosContext.terminal` where it becomes one. **`apply_kos_op_result`**
routes the same kinds to the same helpers, and is only the fallback in
`koskari_eval` for a raw result (§1.2). No YIELD comes to it: a yield is
delivered by `kos_yield_deliver` or is a winding goal's answer.

```mermaid
flowchart TD
    kind{"r.kind"}
    repro["NORMAL / POLL / REPROLOGUE<br/>→ prologue"]
    raise["RAISE<br/>→ process_raise"]
    await["AWAIT(v)<br/>eval_event_await<br/>demand check → suspend or STOP"]
    ret["RETURN(v)<br/>eval_event_return<br/>unwind/pop/deliver<br/>(frame fast path, resume above GEN, parent deliver)"]
    ctrl["CONTROL_RETURNED<br/>kos_eval_post_opcode_control_returned_after_hook<br/>→ kos_dyn_return_into_top → DISPATCH or REPROLOGUE"]
    stage["RESUME<br/>stage the delivery → prologue"]
    fatal["FATAL<br/>returned as KOS_RES_FATAL"]

    kind -->|"NORMAL / POLL / REPROLOGUE"| repro
    kind -->|RAISE| raise
    kind -->|AWAIT| await
    kind -->|RETURN| ret
    kind -->|CONTROL_RETURNED| ctrl
    kind -->|RESUME| stage
    kind -->|FATAL| fatal
```

An event helper's DISPATCH answer is threaded from `ctx->pc` by its
caller: the trampoline loop or the event's thread function.

**`eval_event_yield`** takes the GEN its caller found with
**`kos_dyn_yield_gen`** and freezes it through **`kos_dyn_gen_freeze`**;
a span the freeze leaves unfrozen, one holding a dyn-wind or a
dyn-with, is wound out first (`eval_yield_unfrozen`, §6.6).
`kos_dyn_yield_gen` walks outward from the running frame to the nearest
GEN; with none it raises `RuntimeError`.
Whether **`koskari_eval`** stops depends on flattened iterator delivery:
- If the live frame, once the freeze has detached the GEN, carries a
  resume (a for-each step, a next request, a yield-from waiting on its
  installed delegate), the payload is handed to it through
  **`iter_deliver_to_resume`**, which answers `EVAL_RESUME(val)`; the
  yield's thread function tail-calls `kos_eval_resume_live`, which
  clears the resume and enters it. The for-each and next resumes finish
  the step and push or store the element; yield-from's element kinds
  re-emit it as the delegating generator's own yield (`YF_EMIT`). That is itself a
  fresh YIELD event -- walk and freeze the delegating **GEN**, then
  deliver to the next frame's resume. Each hop is one walk plus one
  delivery, so nested **for-each / yield-from / generator** stacks
  compose to arbitrary depth. Never a search outward: a frame waiting
  on its own step sits between the producer and any enclosing region.
- Otherwise (no resume waiting; the caller of `koskari_eval` consumes the generator)
  **`KosContext_SetSuspensionEvent(ctx, KOS_SUSP_YIELD)`** and return
  `EVAL_YIELD(val)`; the caller resumes via **`revive_yield(send_val)`**.

**`eval_event_await`** checks `kos_eval_in_demand(ctx)` first (see §7.5); on
denial, it raises a sync-violation exception. On normal suspension it calls
**`KosContext_MarkSuspendedNotRunning`** and returns `EVAL_AWAIT(val)`.

**Returns.** `op_RETURN` pops the value and tail-calls
`kos_return_deliver`, which owns the four return shapes that need no
walk and threads them itself, so most returns never reach
`eval_event_return`: a **plain bytecode parent** (the returning frame is
dyn_top and records `KOS_FRAME_PARENT_IS_FRAME`, and the parent has code
and no resume → `eval_plain_return`: inline retarget, push, then
`KOS_THREAD_NEXT` into the parent's instruction at its saved pc); a
**resume-carrying frame parent** with a settled value (the same recorded
fact, with a resume set on the parent: the pair is cleared,
`eval_frame_return_retarget` frees the callee, and `RESUME_HOP` enters
the resume with the value, §8.2); a **region** over a plain parent
(`kos_return_is_region` → `eval_region_return`: any parent that is not a
frame, a GEN or a PROMPT, beneath a frame with no resume waiting,
retargeted from the same cached facts; the value is pushed onto the
region's segment, and a region that carries `KOS_DYN_CAP_LEAVES`
(WITH, WIND) reacts through `kos_dyn_return_into_top` before
`kos_eval_delivery_done`, the rest dispatch directly); and a region with
no such hook over a **frame waiting on a resume**
(`kos_return_is_region_resume` → `eval_region_resume_return`: a
provider's step frame, or its in-hand call of a Koskari function, under
a for-each region; the step resume is entered through `RESUME_HOP` with
the region at dyn_top; a PROMPT parent is declined here too). Anything else -- an extent above the
returning frame, a generator or prompt parent, a missing retarget cache, an
unsettled value -- takes the general path
below inside `kos_return_deliver`; the other producers of a RETURN
(POP_FINALLY through `RESULT_RETURN`; the values.c and eval_call.c
termini and a resume's completion through `RESULT_RELAY`) tail into the
same function.

**`eval_event_return`** handles such a frame return. When try/with/wind nodes
sit above the frame, **`eval_event_return_unwind`** runs
**`kos_dyn_unwind_return`**; both converge on
**`eval_event_return_at_frame`**, which dispatches on the frame's parent:
- **Plain parent frame** (no resume set): `eval_plain_return` -- the same
  transition the opcode's fast arm uses; `EVAL_DISPATCH()` threads again.
- **GEN parent:** the gen chain is unwound
  (`kos_dyn_teardown_gen_exhausted`) and the consumer frame's resume
  takes the end through `iter_deliver_to_resume` with StopIteration
  carrying the return value; the resume's exhaustion tail runs
  (else-pc branch, default push, or StopIteration re-emit per site
  arity, and the step finished as exhausted). A GEN at the context
  root (an adapter runs it) returns `EVAL_RETURN(val)`; a GEN with a
  parent and no resume waiting is `EVAL_FATAL`.
- **PROMPT parent:** the frame is a reset's body, or a shift's or an
  abort's handler run above the reset's prompt, and it ends the prompt.
  `kos_dyn_pop_frame` and `kos_dyn_pop_prompt` pop both, and the value is
  the reset's: `eval_parent_return_deliver` hands it to whatever is
  below, as any callee's return. A prompt at the context root ends the
  context: `EVAL_RETURN(val)`, as a root GEN does.
- **Other parents** (WIND, TRY, WITH, a stepping FOREACH region whose
  grafted invoke is returning, a resume-carrying frame the fast arm
  declined): pop the callee frame, then
  **`eval_parent_return_deliver`** (a resume-carrying parent at
  dyn_top takes the value as a RESUME answer, threaded into
  `kos_eval_resume_live`; one under a WIND or WITH node has it staged
  in the pending slot; a plain parent takes it on its stack, then
  `kos_dyn_return_into_top`), then
  **`kos_eval_delivery_done`**: `EVAL_DISPATCH()` when a plain bytecode
  frame is current with nothing staged, else `EVAL_REPROLOGUE()`.
- **No parent:** root frame -- returns `EVAL_RETURN(val)`.

**CONTROL_RETURNED path** (`kos_eval_post_opcode_control_returned_after_hook`):
reached through `kos_eval_control_returned`: when the current node is a
WIND or WITH (its installed callee has popped), runs
`kos_dyn_return_into_top`; a RAISE from it goes to `process_raise`, and a
return the unlink hands back resumes through `KosEval_ResumeReturn`. A
frame-topped chain has no hook work: a frame sitting on a
pending WITH is that WITH's `__enter__` or `__exit__` callee itself, and a
return into it from its own callees leaves the pending phase alone. Every
path ends in **`kos_eval_delivery_done`** (§3.2). All paths use
`KosOpResult` directly.

---

## 3. Opcode Signaling

Every handler, resume, and phase helper speaks **`KosOpResult
{KosOpResultKind kind; PyObject *val}`**, built with the `EVAL_*` macros in
`eval.h`. A handler that continues does not return at all: its `RESULT_*`
macro tail-calls the next handler (§2.5). A `KosOpResult` is a helper's
answer to the handler that called it, and the handler's `RESULT_RELAY`
turns each kind into the tail call that handles it; a `KosOpResult`
reaches `koskari_eval` only as a boundary, marked terminal on the
context by its event. An unmarked one is applied there by
`apply_kos_op_result` (§2.6).

```mermaid
flowchart TD
    subgraph opcode_return["KosOpResult kinds"]
        rn["EVAL_NORMAL()<br/>next instruction is at ctx->pc"]
        rp["EVAL_POLL()<br/>as NORMAL, breaker up → kos_eval_poll"]
        rr["EVAL_REPROLOGUE()<br/>→ kos_eval_prologue"]
        re["EVAL_RAISE()<br/>PyErr set → kos_eval_raise"]
        ry["EVAL_YIELD(v)<br/>→ kos_yield_deliver"]
        ra["EVAL_AWAIT(v)<br/>→ kos_eval_await"]
        rret["EVAL_RETURN(v)<br/>→ kos_return_deliver"]
        rd["EVAL_DISPATCH()<br/>→ thread from ctx->pc"]
        rs["EVAL_RESUME(v)<br/>→ kos_eval_resume_live"]
        rc["EVAL_CONTROL_RETURNED()<br/>→ kos_eval_control_returned"]
        rf["EVAL_FATAL()<br/>non-PyErr fault; returned as KOS_RES_FATAL"]
    end
```

### 3.1 Opcode Handler Return Macros

| Macro | Kind | Meaning |
|-------|------|---------|
| `EVAL_NORMAL()` | `KOS_RES_NORMAL` | The next instruction is at `ctx->pc`; a helper returns it to a handler, whose `RESULT_RELAY` threads. |
| `EVAL_POLL()` | `KOS_RES_POLL` | As NORMAL, from a frame install that found the breaker up; the relay tails into `kos_eval_poll`. Loop-internal. |
| `EVAL_REPROLOGUE()` | `KOS_RES_REPROLOGUE` | Run the prologue before the next instruction (staged delivery, transfer goal, a code-less frame now current); every thread function tails into `kos_eval_prologue` on it. |
| `EVAL_RAISE()` | `KOS_RES_RAISE` | **`PyErr`** set; `kos_eval_raise` runs **`process_raise`**. A walk that finds no handler marks the result terminal. |
| `EVAL_YIELD(v)` | `KOS_RES_YIELD` | Generator yield with payload `v`; `kos_yield_deliver` runs **`eval_event_yield`**. A recorded suspension is terminal. |
| `EVAL_AWAIT(v)` | `KOS_RES_AWAIT` | Suspend on awaitable `v`; `kos_eval_await` runs **`eval_event_await`** (demand check first). A recorded suspension is terminal. |
| `EVAL_RETURN(v)` | `KOS_RES_RETURN` | Frame return with value `v`; `kos_return_deliver` threads its plain arms and otherwise runs **`eval_event_return`** (unwind / pop / deliver: parent frame, the consumer's resume above a GEN, or the caller). A root return is terminal. |
| `EVAL_DISPATCH()` | `KOS_RES_DISPATCH` | Live regs already retargeted, nothing pending; the caller threads from `ctx->pc`. Loop-internal. |
| `EVAL_RESUME(v)` | `KOS_RES_RESUME` | The live frame's resume takes `v` (NULL with `PyErr` set for a failure); the relay and the event thread functions tail into `kos_eval_resume_live`, which clears the resume and enters it. Loop-internal. |
| `EVAL_CONTROL_RETURNED()` | `KOS_RES_CONTROL_RETURNED` | A plain-Python tail call completed (`kos_py_tail_deliver`, `eval/eval_call.c`, its only producer); `kos_eval_control_returned` runs **`kos_eval_post_opcode_control_returned_after_hook`**. |
| `EVAL_FATAL()` | `KOS_RES_FATAL` | Non-`PyErr` internal fault; `koskari_eval` returns `KOS_RES_FATAL` immediately. |

The threaded transfer macros sit beside these: **`TAILCALL(fn, ctx, arg,
value)`** hands control to a `KosThreadFn` as the caller's last act;
**`DISPATCH(kind, ctx, arg, value)`** takes a `KosResumeKind`, stages the
value as its delivery and tail-calls `kos_eval_prologue` (§8.2); **`RESULT_ENTRY(ctx, r, resume,
state)`** ends a resume with a CPS entry's outcome (§8.2).

### 3.2 What Opcodes Signal and When

- **Continuing** (`RESULT_NEXT` / `PUSH` / `STEAL` / `JUMP_AT` / `CONTINUE` / `RELAY`): the next handler runs by tail call. Used by almost all opcodes on the success path, and by the call handlers after an install (the callee's first instruction is at `ctx->pc`, so those end in `RELAY` or `CONTINUE`).
- **`EVAL_REPROLOGUE()`**: Used after pushing a transfer goal or leaving a code-less frame current, so the prologue can drain or deliver before the next instruction.
- **`EVAL_YIELD(v)` / `EVAL_AWAIT(v)`**: Emitted from YIELD, YIELD_FROM, AWAIT, and auto-await after CALL. A flattened generator's yield, whose consumer frame carries a resume, answers `EVAL_RESUME(v)` instead and no boundary is visible to the caller.
- **`EVAL_RETURN(v)`**: RETURN threads its own plain, extent, and resume-parent shapes (§2.6); it signals only when a walk or another parent kind is involved, and `eval_event_return` then owns unwind, frame pop, and delivery.
- **`EVAL_CONTROL_RETURNED()`**: a plain-Python tail call's completion; the hook runs `kos_dyn_return_into_top` when a WIND or WITH is at dyn_top.
- **`EVAL_DISPATCH()`**: loop-internal. **`kos_eval_delivery_done`** produces it when an in-eval delivery (`eval_region_return`, or the control-returned hook) leaves a plain bytecode frame current with nothing staged, no error, and no goal active; the thread function that ran the event threads from `ctx->pc` directly. Anything else yields `EVAL_REPROLOGUE()`, and the thread function tails into the prologue to deliver.
- **`EVAL_RAISE()`** (`RESULT_RAISE`): Any error path with `PyErr` set; a handler tails into `kos_eval_raise`, a helper returns it for the relay to do the same.

### 3.3 Boundary Events and Parent Frame

**Caller-visible** **`koskari_eval`** boundaries are returned as `KosOpResult`
kinds `KOS_RES_RETURN`, `KOS_RES_RAISE`, `KOS_RES_YIELD`, and `KOS_RES_AWAIT`.
Internal post tags (`KOS_RES_CONTROL_RETURNED`, and the loop-internal
`KOS_RES_REPROLOGUE` / `KOS_RES_DISPATCH` / `KOS_RES_RESUME` /
`KOS_RES_POLL`) are not surfaced to the caller; they route to internal
helpers and back into the loop.

**Surface** boundaries:

- **RETURN** → `KOS_RES_RETURN` for a root frame, or a frame whose GEN
  or PROMPT parent is the context root.
- **RAISE** → `KOS_RES_RAISE`; `PyErr` is authoritative.
- **YIELD** → `KOS_RES_YIELD` when, after the freeze, no live frame
  carries a resume. A yield with no GEN raises (§6.5).
- **AWAIT** → `KOS_RES_AWAIT`

When the frame **has a parent** (normal nested CALL return): the RETURN opcode
threads straight into a plain parent, an extent over one, or a resume-carrying
parent (§2.6); otherwise it signals **`EVAL_RETURN(val)`** and
**`eval_event_return`** pops the frame and delivers -- the consumer
frame's resume above a GEN via **`iter_deliver_to_resume`**, or
**`eval_parent_return_deliver`** for other parents (a RESUME answer for a resume-carrying parent at dyn_top, the pending slot for one under a WIND or WITH node, or a push onto
the caller's stack, then **`kos_dyn_return_into_top`**, then
**`kos_eval_delivery_done`**). The caller does **not** get a
`KOS_RES_RETURN` for that step; the evaluator keeps running in the caller.

A reset completes through RETURN: its body, or a shift's or an abort's
handler, is the frame on the prompt, and that frame's return pops the frame and the
prompt and delivers below. An applied delimited continuation completes
the same way: the copy of the reset's body returns into the copy of the
prompt, which delivers to the call site (§6.4).

---

## 4. Exception Handling

### 4.1 Exception Flow

**`process_raise`** is the unified RAISE ingress: all PyErr /
`KOS_RES_RAISE` ingress converges on it -- a threaded handler's raise
(`kos_eval_raise`), post-opcode results (`apply_kos_op_result`), the
prologue's pending PyErr, a poll's included (`kos_eval_prologue`),
revive-throw (`eval_phase_entry` `KOS_MODE_EXCEPTION`), the demand
denial in `eval_event_await`, the control-returned hook, and transfer
goal step failures (`kos_eval_drain_goal`). Its ordering contract
(documented on the function): guard → drop the staged delivery → single
continuation-signal test → abandon of the stepping goals →
`handle_continuation_apply` → `kos_dyn_unwind_raise` → outcome map
(REPROLOGUE / RESUME into the live frame's resume / AWAIT with
suspension tagging / RAISE / FATAL). The one non-ingress carve-out is in
`kos_eval_drain_goal` and `kos_eval_goal_thread`: a foreign cc-unwind's
boundary raise (signal delivery, not a failed transfer), a RAISE with
`ctx->terminal` set, is returned as it stands and never comes back
through `process_raise`.

```mermaid
flowchart TD
    exc["Exception occurs (PyErr set)"]
    process["process_raise(ctx)"]
    cc_check{"KoskariContinuationApply?"}
    handle_cc["handle_continuation_apply"]
    own{"Own token?"}
    invoke["kos_invoke_continuation<br/>push goal → REPROLOGUE"]
    foreign["cc-unwind goal (foreign token)<br/>push goal → REPROLOGUE"]
    try_local["kos_dyn_unwind_raise(ctx)"]
    cap{"CATCH cap?"}
    dispatch["handle(RAISE)"]
    consumed{"CONSUMED?"}
    jump["TRY / FINALLY: jump to handler (node HANDLER_PC)"]
    pop["unwind/pop node"]
    frame_edge{"dyn_top == frame?"}
    cross["note frame in trace,<br/>pop frame (a flattened GEN is<br/>torn down with it), continue"]
    exit_edge{"NULL parent or<br/>root GEN parent?"}
    no_handler["EVAL_RAISE()<br/>(PyErr set, traceback injected)"]

    exc --> process
    process --> cc_check
    cc_check -->|yes| handle_cc
    handle_cc --> own
    own -->|yes| invoke
    own -->|no| foreign
    cc_check -->|no| try_local
    try_local --> frame_edge
    frame_edge -->|yes| exit_edge
    exit_edge -->|yes| no_handler
    exit_edge -->|no| cross
    cross --> try_local
    frame_edge -->|no| cap
    cap -->|yes| dispatch
    dispatch --> consumed
    consumed -->|yes| jump
    consumed -->|no| pop
    cap -->|no| pop
    pop --> try_local
```

### 4.2 kos_dyn_unwind_raise

Walk from `dyn_top` toward the chain root (`dynchain/dyn_walk.c`). The
walk **crosses frame boundaries** -- a raise leaves the evaluator loop only
at the chain root (NULL parent) or a GEN at the context root. Per iteration:

0. **Resume first**: when the live frame has a resume set, the walk
   answers `EVAL_RESUME(NULL)` before anything else -- at entry, and
   after every pop or generator teardown that reveals a frame with
   one. The resume takes the failure as a NULL on a settled chain; a
   decline clears it and re-enters the walk from the same `dyn_top`.
   The walk never calls a resume itself.
1. **Frame crossing** (`dyn_top == frame`, the frame has no resume):
   if the frame's parent is NULL, or a GEN at the context root, exit
   the walk (boundary raise). A flattened GEN is finished as exhausted
   and torn down, and the walk continues into the consumer's regions.
   Otherwise record the frame into the exception's trace
   (`kos_eval_note_crossed_frame`), pop it, and continue in the
   caller's section.
2. **Cap fast check**: only nodes with `KOS_DYN_CAP_CATCH`
   (TRY, FINALLY, GEN, WIND, WITH) are dispatched;
   a node with no skip bit (§11, "Capabilities and the skip link")
   leaves through `kos_dyn_release_top`, with no offer and no
   obligation, its leave answering NORMAL. Dispatch
   outcomes:
   - **CONSUMED** by TRY or FINALLY (**node-authoritative**: a live,
     enabled node consumes on its own state; its `HANDLER_PC` was fixed
     from the extent table at push time -- there is no runtime extent
     lookup): clear the stack block, set PC to the node's handler, disable
     the region, add the frame to the traceback, make the exception
     handler-visible (`KosExc_Install`, the displaced state saved on the
     region; a FINALLY keeps its own reference in `handling`) and clear
     PyErr; the region then holds an effect (`KOS_DYN_CAP_EFFECT`), which on a FINALLY is its record of handling a raise → `EVAL_REPROLOGUE()`.
     **CONSUMED** by GEN: at the context root,
     `kos_eval_prepare_boundary_raise` → `EVAL_RAISE()`; a flattened GEN
     whose frame is already gone is unlinked with RAISE, and the walk
     continues into the consumer's regions. The GEN's own unlink
     (`kos_dyngen_unlink`) frees the node and then finishes the
     generator (`kos_dyngen_finish_owner`), with the raise held across
     the free.
     **CONSUMED** by WIND or WITH (`kos_dynwind_handle`,
     `kos_dyn_with_handle`): a node whose body was running takes the
     exception onto itself as its obligation (§4.4,
     `kos_dyn_ob_take_raised`) and its after segment or `__exit__`
     runs as the handler. A call still to return ends the walk with
     that call to run (`EVAL_REPROLOGUE()`, or `EVAL_AWAIT` for an
     awaited `__exit__`), and the node's own unlink raises the
     exception again, or goes on, when the call returns. A WITH whose
     `__exit__` returned in hand and consumed the raise finishes its
     own unlink there, None pushed and the PC past its block →
     `EVAL_REPROLOGUE()`.
     **PASS** by WIND or WITH: one never entered, one with a call
     already in flight, a WIND with no after segment, a WITH whose
     `__exit__` returned in hand with the exception still to be
     raised, and one whose teardown raised.
3. **Pop**: `kos_dyn_unlink_top(ctx, RAISE)`; a barrier (PROMPT) is
   crossed in the same unlink. No node runs code as it is popped
   here.
   - `KOS_RES_NORMAL` → the node is gone and the walk goes on.
   - `KOS_RES_RAISE` → the node is gone and its unlink raised again an
     exception it had taken, or chained one it was holding under the
     exception in flight as `__context__`
     (`kos_exc_supersede_chain`): a teardown's exception supersedes
     the one it ran under. The walk goes on.
   - anything else, or a node still in place → `EVAL_FATAL`.
4. No handler at the chain root: `kos_eval_prepare_boundary_raise`
   (traceback injected, context marked dead), leave PyErr set →
   `EVAL_RAISE()`.

### 4.3 Traceback Injection

The traceback object is the record. `trace_frame` (`eval.c`) adds one entry for a Koskari frame to the exception in hand: an empty Python code object named for the frame's file and function, built once per code object and kept in its `extras` (`trace_code`), a Python frame over it whose globals carry the frame's trace data as `__koskari_trace__`, and a traceback object built directly, as `PyTraceBack_Here` builds one, with the line of the frame's acting pc as its `tb_lineno`. The shared code object's location table names no line on 3.11 and later, so the traceback tooling reads the entry's line; the synthesized frame's own `f_lineno` is `None` there. The Python frames are pooled per code object, up to 64 in its `extras` (`trace_frame_take`): the least recently issued is taken again, its trace data rewritten in place, when the pool holds the only reference to it and nothing else holds its globals or trace data; otherwise a new one is built, so a frame a live traceback or a stored exception holds is never rewritten. The value's `__traceback__` is set to the extended traceback on every version. A frame with no file (the code-less root of a demand eval) adds nothing, and neither does the frame the most recent entry already shows (`traceback_ends_with_frame`, compared by node id), so a re-raise out of a handler does not list the handler's frame twice. Entries are added innermost first, so the printed order is outermost first, as for Python frames; a raise that crossed Koskari, Python and Koskari again has each Koskari frame in its place, and the formatter (`format_exception_with_koskari_trace`) renders each frame where the traceback holds it. Two callers:

- `kos_eval_note_crossed_frame` adds the running frame, flushing the live pc first. The raise walk calls it before each frame pop, before a flattened generator's teardown, and when a TRY or FINALLY consumes the raise, so the handler's `e.__traceback__` holds the Koskari frames.
- `inject_eval_frame_traceback` adds every frame still live on the chain, innermost first, when the exception leaves the context. A `KoskariContinuationApply` is not decorated.

`kos_eval_prepare_boundary_raise` flushes the live pc, runs the boundary injection (an exact `GeneratorExit` is not decorated: it is the close protocol's signal and is discarded by the close eval), marks the context dead, and marks the result terminal. It is called at:
- `kos_dyn_unwind_raise`, at a root GEN and when the walk finds no handler
- `process_raise`, only for its guard (entered with no exception set)
- `goal_deliver` (xfer_goal.c), when a transfer goal raises at its boundary

### 4.4 Exception state carriers

Four distinct carriers, each with one job:

- **PyErr** (thread state) -- the exception **in flight** during a raise
  walk. Never survives a suspension.
- **Node obligations** (`KosObligation` on WIND and WITH, `kos_dyn_node_ob`)
  -- what a node owes when it is unlinked: a VALUE (the wind body result, a
  with's body value), an EXCEPTION **stored** while the after-thunk or
  `__exit__` works (the raise walk stores it; `__exit__` handles it), a
  RETURN crossing a leave in flight, or SWALLOWED (a with's `__exit__`
  consumed the raise; None stands in for the body value).
  Inline in the node arm, one slot per
  node, cleared by the unlink's release table (kind x event, §6.3) or by
  node free. Traversed by the GC through the node.
- **`KosContext.exc_info`** (a `KosExcState`) -- the context's
  **handler-visible** state (`sys.exc_info`), swapped with the thread slot
  at `koskari_eval` entry/exit through `KosExc_FetchFrom` / `KosExc_Install`
  (§1.1). exc_info itself is the bytecode contract only
  (`EXCEPTION` / `CHECK_EXCEPTION` read it; TRY/FINALLY consumption
  writes it) -- never a cross-suspension or cross-context stash.
- **Node handler state** -- what a node needs to do its own job stays in
  the node payload: WITH's `phase` and `entered`, FINALLY's
  `handling_control` and `handling`, PROMPT's tag.

---

## 5. Control Transit (Event-Driven Model)

Dynamic nodes on the dynchain participate in control flow through a small
lifecycle vocabulary and a two-phase transit model: **handle** then **unwind**
(unless the transit is AWAIT, which does not walk or pop the chain).

### 5.1 Lifecycle vocabulary

- **push(node)** -- Link the node onto the dynchain (structural only: stack
  block, namespace, frame resources). No user code, suspension, or transfer.
- **wind(node)** -- Enter the node’s active extent; may run user code (`__enter__`,
  dynamic-wind before-thunk, parameterize bindings) and may suspend or start a
  transfer. Often paired with **push** on construct entry and on transfer
  re-entry.
- **resume(node)** -- Normal return to an already-active node after a
  subordinate step; node stays on chain. Payload is delivered by pushing to TOS
  then redispatching (send value, await result, yield-from delegate step).
- **handle(node, event)** -- Offer a **control transit** (RETURN, RAISE,
  BREAK, CONTINUE). Does **not** unlink the node; outcome is PASS,
  CONSUMED, or ERROR (see §5.4).
- **unwind(node, event)** -- Leave the extent semantically; event records *why*.
  Used for after-thunks, teardown, and walking the chain during transits.
- **pop(node)** -- Structural unlink (usually after unwind).
- **free(node)** -- Destroy storage. The chain frees every node it holds,
  the generator node included; a span a yield has taken off the chain is
  the generator object's to free.

### 5.2 Construct entry

On entering constructs such as `with`, `dynamic-wind`, or handler scopes, the
evaluator performs **push** then **wind**. **push** stays cheap; **wind** runs
side-effectful entry and may suspend. Separating them avoids running user code
before the node is fully linked.

### 5.3 resume vs handle

- **resume** -- Ordinary continuation **within** the current extent (value on TOS,
  node still installed).
- **handle** -- A **control transit** that may cross nodes (return, raise,
  break, continue, abort).

Keeping this distinction stable lets opcode and transfer machinery stay generic
while node kinds specialize behavior.

### 5.4 handle(node, event)

`kos_dyn_handle(ctx, node, event, val, path, out)` offers a local signal to the node at `dyn_top`. It is one switch on the kind, calling `kos_dyntry_handle`, `kos_dynfinally_handle` or `kos_dyngen_handle`; any other kind passes. `val` and `path` are what a return, break or continue carries. The node may:
- **PASS** -- pass through unchanged; the walk unwinds it and goes on
- **CONSUMED** -- take the signal over: an enabled TRY on RAISE; an enabled FINALLY on RAISE, RETURN, BREAK and CONTINUE; a GEN that is the root of a generator's context on RAISE. The kind has done the whole take-over (operands, pc, its own state, the exception state), the walk ends and `*out` is its answer
- **ERROR** -- fail taking it; the walk ends with `*out`, and `val` is consumed as for CONSUMED (the root GEN of a generator's own context refuses an abort in the prompt seek, with `KoskariPromptUnreachable`, not here)

A flattened GEN passes a RAISE, converting an escaping stop first, and the walk's unlink leaves and frees it. A raise that reaches a frame standing on a GEN does not come here: `kos_dyngen_frame_raised` frees frame and GEN together.

A TRANSFER is never offered. A goal's LEAVING unlinks each node with
TRANSFER; a TRY or FINALLY is local to its frame, and the unlink restores
its saved exception state and runs no handler or finally body.

The caps bitfield is the **fast first check** before dispatch: the RAISE
walk consults `KOS_DYN_CAP_CATCH` and only dispatches
cap-positive nodes (TRY, FINALLY, GEN, WIND, WITH); cap-negative nodes
skip the kind-switch entirely and go straight to unwind/pop. A
`KOS_DYN_CAP_BARRIER` node (PROMPT) is offered nothing and is
crossed by the raise walk's unlink itself (`kos_dyn_unlink_top`).

### 5.5 The unwind walks

Four walks, each over the running context, tear nodes down for one reason: `kos_dyn_unwind_raise` (RAISE), `kos_dyn_unwind_return` (RETURN), `kos_dyn_unwind_to_loop` (BREAK and CONTINUE), and `kos_dyn_unwind_to_node` (a targeted unwind to a chosen node). A continuation transfer, a shift's abort included, leaves nodes through a transfer goal's LEAVING phase with TRANSFER (§6). The reason reaches a node as a `KosXferEvent` (NONE, RETURN, RAISE, BREAK, CONTINUE, TRANSFER) so it knows *why* it is being torn down; transfer-aware nodes (e.g. `dynamic-wind`) use it for after-thunks.

The walks share one step, the test of the skip bits (`KOS_DYN_CAP_SKIP`: INTERCEPT, LEAVES, WINDS, EFFECT, BARRIER, CATCH). A node with none leaves through `kos_dyn_release_top(ctx, node, ev)`: no offer, no obligation, no goal bookkeeping, and a leave (`kos_dyn_leave`), asked under the walk's event, that answers NORMAL. A node with one is offered the event when the walk offers and the node carries INTERCEPT (`kos_dyn_handle`), and leaves through `kos_dyn_unlink_top`, which asks it to leave under the event. A shift's abort, which keeps what it leaves, takes every node through `kos_dyn_unlink_top_keep`. `kos_dyn_walk(ctx, const KosTransit *t, stop)`, inlined over a constant `KosTransit` (the event and the offer mask) per caller, is that loop for the return walk, the loop walk and `kos_dyn_unwind_to_node`. The raise walk keeps a loop of its own for the frame crossing, the GEN teardown and the wind exception preserve, and `goal_leave` keeps one in `xfer_goal.c`; both take the same release for a node with no skip bit.

A walk that removes nothing follows `skip` and so visits only nodes with a skip bit: the generator freeze, the prompt seek of an abort and of a shift, `kos_dyn_find_gen` and `transform_chain_gens`. Two searches visit every parent: `kos_dyn_find_loop`, since the region must be in the running frame and a frame has no skip bit, and `kos_dyn_find_cc`, since a CC has no skip bit.

### 5.6 Transit types

| Transit | Walk | Key functions |
|---------|------|----------------|
| RETURN | handle(RETURN) per node above the frame; an enabled FINALLY consumes and may overwrite the value; if not consumed, unwind → pop callee frame; a plain parent takes the value through `eval_plain_return`, a PROMPT parent is popped with the frame and the value goes below it, any other non-GEN parent takes it through **`eval_parent_return_deliver`** after the pop. A root frame, or a frame whose GEN or PROMPT parent is the context root, returns `EVAL_RETURN(val)`. | `kos_dyn_unwind_return`; `eval_event_return_at_frame` |
| RAISE | handle(RAISE) on nodes with the CATCH cap; TRY/FINALLY catch (node-authoritative); else unwind → pop, **crossing frames** (each added to the traceback) until the chain root or a root GEN; an async teardown stores the exception as the node's obligation; teardown failures supersede with `__context__` | `process_raise` → `kos_dyn_unwind_raise`; `kos_dyn_handle` behind the CATCH gate (§4.2, §4.4) |
| YIELD | No offer and no unlink: a yield is not an unwind. **`kos_dyn_yield_gen`** locates the GEN; **`eval_event_yield`** freezes it, then delivers to the receiver or stops. The freeze is a skip walk that swaps out the state of the span's `EFFECT` nodes; a span holding a `WINDS` node (a dyn-wind, a dyn-with) is wound out first, by a goal that runs each leave (§6.6) | `kos_dyn_yield_gen`, `kos_dyn_gen_freeze`, `eval_yield_unfrozen` |
| AWAIT | **No** chain unwind or pop; full dynchain preserved; evaluator returns `EVAL_AWAIT(val)` | AWAIT opcode, `revive_await` |
| BREAK / CONTINUE | Find the nearest enabled LOOP or FOREACH in the running frame (`kos_dyn_find_loop`); offer handle to each node above it (an enabled FINALLY consumes and re-issues at POP_FINALLY), else unlink it; the region then takes the event by its own handle (`kos_dynloop_handle`, `kos_dynforeach_handle`): a CONTINUE stores the result on the region and continues at its continue pc, a BREAK pops the region, pushes the result and continues at its break pc | `kos_dyn_unwind_to_loop` |
| ABORT | No offer: one walk locates the nearest prompt with the tag, for an abort and for a shift; a prompt whose tag differs is crossed, a flattened GEN is crossed, and the root GEN of a generator's own context refuses the walk with `KoskariPromptUnreachable`. The abort to the prompt follows (§6.4) | `kos_prompt_seek`, from `kos_abort_prompt` and `kos_shift_capture`; `kos_abort_to_prompt` |

**YIELD details:** The span from dyn_top down to the GEN leaves the live
chain into the generator object's state. A `finally` and a plain
`with` run nothing at a yield and return with the next install; a
`parameterize`'s cells are swapped out and back with the span; a
`dyn-wind` and a `dyn-with` are left before the
value is presented and entered again by the next step (§6.6);
the GEN leaves the chain with it and rests in the same state. **Top-level**
generator (a GEN at the chain root): suspend and return the yield value.
**Flattened** iterator stepping (a consumer frame carrying a for-each,
next or yield-from resume, `KosDynGen_IS_FLATTENED`): the delivery
answers `EVAL_RESUME` and `kos_eval_resume_live` enters the consumer's
resume. **`op_YIELD`** only tail-calls `kos_yield_deliver`, which runs
the same **`eval_event_yield`** for every yield, a root generator's
included.

**Generator close:** `close` uses the normal exception path (GeneratorExit via
RAISE transit), not a separate inbound channel.

### 5.7 Generator node

`KOS_DYN_GEN` marks a generator's span on the chain while it is **installed** (when Python steps a Koskari generator via `send`/`throw`, or a Koskari consumer steps it on its own chain); the generator's root frame has the GEN as its parent, and the GEN's parent is the consumer's top or NULL at the context root. The node is a marker: it names the generator object, borrowed, and the object's state record. Everything the generator keeps between steps lives in that record on the object: the resting span, its bottom frame, the consumer depth the span is numbered for, the two register snapshots of the flattened step cycle, the effect list, the winding pieces and their goal's storage (§6.6), and the started and busy flags. A span's frame count is not stored: depths are contiguous, so it is the top frame's depth minus the bottom frame's plus one. The node itself rests there between installs too, so a step reuses it rather than the freelist. A generator object is created with its unstarted frame alone as the span; the first install creates the node.

- **YIELD**: no node is offered the event. **`kos_dyn_yield_gen`** walks outward from the running frame to its GEN, and **`eval_event_yield`** freezes it through **`kos_dyn_gen_freeze`**: the span from dyn_top down to the generator's root frame leaves the chain into the object's state, the GEN unlinks and rests there, the GEN's old parent becomes dyn_top, and the live registers retarget to it. The freeze first collects the span's effect list by a skip walk from dyn_top to the GEN (`KosDynEffects`: the `EFFECT` nodes, innermost first) and swaps each out (`kos_dyn_leave`: a PARAM's cells, a handling TRY's or FINALLY's exception); the install swaps them back from the list's end and walks nothing else. A span with no skip-bit node is one compare, the top's skip link against the GEN. Two entries are inline in the state and a longer list uses an array the state keeps, so a step allocates nothing once it is sized; the list's growth is the only step that can fail, before the chain changes (`kos_dyn_gen_freeze` answers -2 and the yield raises `MemoryError`). A span holding a `WINDS` node that is not an `EFFECT` (a dyn-wind, a dyn-with; a PARAM's cells go out as an effect) is not frozen at once: the freeze answers 1 with nothing changed and the yield winds out (§6.6). Resumption is via **`revive_yield`**, which pushes **`send_val`** onto the stack and continues at the next instruction.
- **Lifetime**: an installed GEN is the chain's, freed with it like any other node; a chain free that reaches a GEN touches neither the object nor its state, and the busy flag is cleared by whatever finishes the object (the unlink of a flattened GEN, a consumer's resume, the generator's teardown, a transform's finalize), so only a raw chain free leaves a step marked running. The borrowed object is alive for as long as the node is installed: the record stepping it (a for-each request, a next request's resume, a yield-from delegate slot, a native frame's record, a Python adapter) sits below the node on the chain or releases its context before the object, and the object clears its own context in its dealloc. The node holds no reference, so a generator dropped by Python dies at its last reference and its close runs there, as CPython's finalizer does; the collector is involved only when user references form a cycle.

Whether control returns to the caller depends on evaluator flattening:
- In the regular case (a GEN at the chain root), `kos_yield_deliver` runs **`eval_event_yield`**, which freezes, calls **`KosContext_SetSuspensionEvent(ctx, KOS_SUSP_YIELD)`**, marks the result terminal, and returns `EVAL_YIELD(val)`; the caller resumes via **`revive_yield`**.
- In flattened async-gen stepping (the consumer frame carries a resume), the delivery runs without an external suspension; otherwise same tail path.
- **ABORT**: the prompt seek crosses a flattened GEN and **denies** at the root GEN of a generator's own context, the prompt being beyond the Python caller that steps it. An abort leaves a flattened GEN through its unlink, which frees the node and then finishes the generator (`kos_dyngen_unlink`, `kos_dyngen_finish_owner`). A shift keeps it: the node takes a reference to its owner, and its keep finishes the generator once the node is off the chain (`kos_dyngen_keep`, `KOS_DYNF_OWNER_HELD`). The generator stays finished until a copy of the GEN is entered (`kos_dyngen_enter`).
- **RETURN** when the frame's parent is GEN: with a consumer frame carrying a resume beneath the GEN, the end delivers internally via **`iter_deliver_to_resume`** and the loop keeps running; a GEN at the context root exits with `EVAL_RETURN(val)` and the caller receives the return value (e.g. StopIteration for sync generators); a GEN with a parent and no resume waiting is `EVAL_FATAL`.

### 5.8 Node behavior categories

- **Lexical / resource nodes** (e.g. `with`): **push** / **wind**, **unwind** /
  **pop**. A WITH carries `KOS_DYN_CAP_CATCH`: offered a raise, it
  takes the exception onto the node, and its `__exit__` may swallow
  it. A yield does not touch a plain one.
- **Transfer-aware nodes** (`KOS_DYN_CAP_WINDS`: `dynamic-wind`, `dyn-with`;
  `KOS_DYN_CAP_EFFECT`: `parameterize`): **unwind** on RETURN, RAISE, BREAK, CONTINUE and
  TRANSFER, and **wind** again when a transfer re-enters them. A yield
  leaves a `dynamic-wind` and a `dyn-with` and the next step enters them,
  without unlinking (§6.6); a `parameterize`'s cells are swapped as an
  effect.
  A plain `with`, `try` and `finally` are local: a TRANSFER unlinks
  them without running exit, handler or finally body, and a yield
  runs nothing of theirs.
- **Interceptors** (`try` / `except`, `finally`): primarily **handle(event)**;
  may transform or swallow transits.
- **Resumable operations without a node** (yield-from): the delegating
  frame's resume is the operation, its state the delegate and its kind
  the delegate's kind and the phase; each suspension sets the next
  phase's kind on the frame; the delivery step runs it. May **handle** for
  delegation.
- **Generator node (`KOS_DYN_GEN`)**: intercepts RETURN/RAISE, and is
  the node a YIELD freezes, as documented in §5.7; at the root of a generator's own context it **denies** ABORT, and a flattened one is crossed. The chain owns the
  node while it is installed; the node borrows the generator object.

**Boundaries:** When a rule would be violated, the responsible node **denies**
in the walk that meets it (e.g. the prompt seek at the root GEN of a generator's own context). **BREAK** / **CONTINUE** targeting fails in
the find phase before unwind if no loop exists in-frame (§6.5).

### 5.9 Inbound events from the caller

- **Value on TOS** -- After **push** to TOS, **resume** runs with the active node
  consuming TOS (yield **send**, await completion, yield-from delegate).
- **Throw / close** -- Delivered as a normal **RAISE** transit (no parallel
  channel). `throw` into await uses `revive_await` + iterator `throw` where
  applicable (see §8).

### 5.10 Implementation map

- **KosXferEvent** -- NONE, RETURN, RAISE, BREAK, CONTINUE, TRANSFER (unwind/handle).
- **KosHandleResult** -- PASS, CONSUMED (the node took the signal over, or failed trying; the walk ends with the kind's answer).
- **kos_dyn_handle()** -- Offer event before unwind on the RETURN, RAISE
  (cap-gated) and BREAK / CONTINUE walks; the kind that takes it does the
  take-over.
- **kos_dyn_unwind_raise() / kos_dyn_unwind_return() / kos_dyn_unwind_to_node()** -- the RAISE, RETURN and targeted walks; each takes the running context and tears nodes down with the matching event.
- **kos_dyn_unwind_to_loop()** -- BREAK / CONTINUE targeting.
- **KOS_DYN_GEN** -- Generator node; intercepts RETURN/RAISE; frozen by YIELD; denies ABORT at the root of a generator's own context.
- **Yield-from kinds** (`opcode/YIELD_FROM.c`) -- `yf_acquired_kind`
  waits on the operand's iterator; `yf_drive_kind`,
  `yf_drive_send_kind`, `yf_drive_next_kind` and
  `yf_drive_provider_kind` wait on the consumer,
  each naming `yf_throw_kind`; `yf_element_kind` waits on the
  delegate's answer to a request, in hand, through installed frames or
  at the revive of an awaited step; `yf_element_thrown_kind` is the
  same wait after a throw, whose failure it raises again at the
  delegating generator's yield (`yf_thrown_back`); each has an async
  twin (`yf_element_async_kind`, `yf_element_thrown_async_kind`) that
  the request sets when its step took the async protocol, so the kind
  says which end is the delegate's; `yf_element_provider_kind` waits
  on a provider's step that installed frames and sets the provider
  drive again; `yf_closing_kind`
  and `yf_closed_kind` wait on the delegate's close. The delegate is
  the state of each; the kind is the phase.
  YIELD_FROM emits only YIELD or AWAIT boundary events (no
  `KOS_SUSP_YIELD_FROM` or `revive_yield_from`).

Primary code: `koskari/lib/dynchain.c` (shell plus `#include` of `dynchain/dyn_*.c`,
`dynchain/dyn_walk.c`, `dynchain/xfer_plan.c`), `koskari/lib/dynchain.h`,
`koskari/lib/eval.c`, `koskari/lib/eval/eval_chain.c`.

---

## 6. Transfer Goals

### 6.1 Overview

A **KosXferGoal** (`xfer_goal.h`) moves control from the current dynamic
chain to a target chain state. It records where control is going (a seam to
leave down to and attach onto, an owned chain to attach, a payload, a resume pc)
and never what to do: **`kos_xfer_goal_drive`** derives the next step from the
live chain on every pass, so a chain that moved under a suspension is its
input.

```mermaid
flowchart LR
    LEAVING["LEAVING<br/>unlink dyn_top down to the seam"]
    ATTACHING["ATTACHING<br/>attach the next piece of the target"]
    ENTERING["ENTERING<br/>enter the split point the piece ended at"]
    DELIVERING["DELIVERING<br/>push payload; retire"]
    LEAVING --> ATTACHING --> ENTERING
    ENTERING -->|target left| ATTACHING
    ENTERING -->|target used up| DELIVERING
```

| Field | Role |
|-------|------|
| `target` | owned chain still to attach on the seam: a copy of a continuation's captured chain, or the one frame an abort runs its handler in; NULL once all of it is attached or when nothing is attached (cc-unwind, or nothing above the ancestor); a winding goal's is the part of the span cut off above the winder it is at (§6.6) |
| `seam` (+ `seam_id`) | borrowed node on the live chain: leave down to it and attach onto it. NULL means the root. Per caller: §6.2 |
| `shape`, `piece_next`, `piece_entered` | what the target's clone recorded (`KosCloneShape`: its bottom, its split points with the registers live at each, the registers at its top), the entry the next ATTACHING splits at, and the entries ENTERING has run |
| `frontier` (+ id) | the node whose thunk the goal waits on; the node carries `KOS_DYNF_GOAL_WAIT` while the wait lasts |
| `payload`, `is_cc_unwind` | what delivery does: push (or stage in the pending slot when the frame delivered to carries a resume), or a boundary raise of a foreign continuation signal. An abort has no payload; a shift's abort carries the continuation, pushed for the handler's first instruction to store |
| `keep`, `keep_tail` | a shift's abort: the continuation LEAVING keeps the nodes it unlinks into, and the last node kept (§6.3); NULL for every other goal, whose LEAVING frees |
| `resume_pc`, `continuation_ref` | `KosOp *` installed when the target is used up (NULL when unset); the Python wrapper kept alive; a winding goal's is its generator, whose storage holds the goal |
| `restore` | the owned copies of the template's nodes for the seam's run, from the seam down to its frame, each put back onto its live node at the first ATTACHING (`kos_dyn_restore`, §6.4) |
| `outer`, `voided_outer` | the waiting enclosing goal; set when LEAVING unlinked a node an outer goal waits on |
| `in_place` | the goal's storage is not its own: it is that of the caller of `kos_xfer_goal_run`, which the goal leaves for the heap if it pauses, or its generator's (`kos_xfer_goal_run_kept`), which outlives it |
| `gen_state`, `is_throw` | a winding goal's only (§6.6): the generator state whose list it works through, and whether its payload is an exception to raise at the yield. The first winder's frame takes its demand bit from the frame below the GEN, recorded in the generator state at the splice |

### 6.2 Goal step rules

1. **Wait.** A leave or enter answering REPROLOGUE or AWAIT makes the goal wait on that node (`frontier`, marked `KOS_DYNF_GOAL_WAIT`); the goal step returns and the thunk runs as an ordinary frame directly above the node.
2. **Resume.** The goal step acts again only when `dyn_top` is the frontier: the thunk's frame came and went. Everything above the frontier belongs to the thunk, including any nested goal it pushes.
3. **ATTACHING is a relink.** The clone already numbered its frames for the frame depth limit (§7.7), linked its back links, and recorded each split point -- the next node that says its enter has something to do (`kos_dyn_node_has_enter`, a switch on the node kind to that kind's own function) -- with the registers live there. The first ATTACHING completes the clone from the registers at the seam (`kos_dyn_settle_clone`), sets the skip links of the copy's tail from the seam (`kos_dyn_repair_tail`: the nodes from the bottom up to its lowest skip-bit node) and restores the seam's run (`kos_dyn_restore`); each ATTACHING then links the next piece, from the target's bottom up to and including the next split point, and loads its registers. No other walk. The piece that uses the target up sets the resume pc. Every outer goal whose frontier LEAVING unlinked is freed (all of them when the seam is NULL).
4. **Outermost first.** ATTACHING and ENTERING alternate until the target is used up: each split point's enter (a before thunk, `__enter__`, a parameter binding) runs with only the extents outside it on the chain, as dynamic-wind runs a before thunk.
5. **Raise.** A raise frees every goal not waiting on a live thunk, from the active one down to the first that waits on one (`kos_xfer_goal_abandon_stepping`). A goal whose thunk is still above its node stays: a raise the thunk catches itself leaves the transfer going, and one that leaves the thunk frees the goal when the walk unlinks the node it waits on (`kos_xfer_goal_thunk_died`). The chain a walk left behind is a chain to raise through.

**Threading.** A goal that leaves itself waiting on a frame a step just installed does not need a prologue pass to start that frame. A run answers NORMAL when the frame can be threaded into, no delivery is staged and the breaker is down (`goal_run_answer`), and the caller threads into the frame. Two sites run a waiting goal themselves, through `kos_xfer_goal_run_pushed`, the raw goal step whose answer has not been through the raise ingress and is relayed as an instruction's: the for-each and yield-from step, for the goal a wound install pushed (`KOS_ITER_INSTALLED_THREAD`), and the region arm of `kos_return_deliver`, which tail calls `kos_eval_goal_thread` when the frame that returned was the one a goal waited on (`kos_xfer_goal_will_drive`). A step through `kos_iter_installed` (a transform's request) goes by the prologue.

Seam and target per caller:

| Caller | Seam | Target | Resume pc |
|---|---|---|---|
| Abort (`kos_abort_to_prompt`, from ABORT and SHIFT) | the PROMPT | the handler's frame, made linked to nothing, standing at its aside's entry | none |
| Delimited call (`kos_call_continuation`) | the caller's `dyn_top`; nothing leaves | a clone of the captured chain, prompt included | none: the copy's top frame stands after its SHIFT |
| Undelimited call (`kos_invoke_continuation`) | the lowest common ancestor of the live chain and the captured chain, matched by node id and phase; NULL when they share no node | a clone of the captured chain above the ancestor's counterpart | the continuation's `resume_pc` |
| Foreign continuation signal (`handle_continuation_apply`) | the root GEN (the boundary to the caller), or NULL | none; `is_cc_unwind` | none |

### 6.3 Unlink and obligations

Every node with a skip bit leaves the chain through **`kos_dyn_unlink_top(ctx, ev)`** (a node with none through `kos_dyn_release_top`, §5.5), a switch on the node kind. A kind with something to do once its node is gone has its own unlink (`kos_dynwind_unlink`, `kos_dyn_with_unlink`, `kos_dyngen_unlink`), and the node of any other kind is asked to leave and is freed (`kos_dyn_release_top`). A kind's unlink asks its node to leave under `ev`, and any answer but NORMAL returns with the node still on the chain; under TRANSFER a WITH without `KOS_DYN_CAP_WINDS` discharges a call in flight and runs nothing else. It then takes the node off the chain and frees it (`kos_dyn_free_top`), and does what is left: a GEN finishes its generator, and a WIND or a WITH has what it stored go on by `ev` (`kos_dyn_ob_resume`; a WITH pushes the None of a swallowed raise itself):

| Obligation \ event | `NONE` (plain pop, hook finished a leave) | `RAISE` | any transfer event |
|---|---|---|---|
| VALUE | pushed onto the revealed block | dropped | dropped |
| EXCEPTION | re-raised | chained as `__context__` of the exception in flight | dropped |
| RETURN | caller error; only `kos_dyn_return_into_top` receives one, handing it back for `KosEval_ResumeReturn` | dropped | dropped |
| SWALLOWED | None pushed (a with's `__exit__` consumed the raise) | None pushed | None pushed |

**Keeping.** A shift's abort does not free what it leaves: its LEAVING (`goal_leave`, with `keep` set) takes each node, with a skip bit or without, through **`kos_dyn_unlink_top_keep(ctx, &node)`**, and links it into the continuation's template (`goal_keep_node`), under the node kept before it and onto the template's bottom, a clone of the prompt. A kept node keeps its links; one whose `skip` is the live PROMPT is re-pointed at the template's clone of it. `kos_dyn_unlink_top_keep` shares no code with `kos_dyn_unlink_top`, so no other leave pays for it. A kept node leaves as a transfer has it leave, and a stored obligation is discarded; what a clone taken before the leave would have recorded stays on the node, since each call of the continuation clones the template and a kept node never runs again:

| Kind | Kept |
|---|---|
| FRAME | namespace revealed; a holder's cache slot and the links to the frame and segment below dropped; the resume left as it is. The function reference stays, so the frame is offered to the function's frame cache when the template is freed |
| NS, COLLECT | namespace revealed |
| TRY, FINALLY | when handling an exception, its effect goes out as at a generator's freeze (`kos_dyntry_leave`, `kos_dynfinally_leave`): its exception comes off the thread into the node's slot and the displaced one goes back |
| FOREACH | the request of a step in flight is finished, as the iterator must be told; the resume on the loop's frame stays, since that frame is kept next |
| PARAM | the outer cells are swapped back (`kos_dynparam_leave`) |
| WIND, dyn-with | the after thunk or `__exit__` runs; one whose thunk is in flight runs nothing, and the exception the thunk handles goes to rest in the node |
| plain WITH | nothing runs; the exception a call in flight handles goes to rest in the node |
| GEN | a flattened one takes a reference to its owner (`kos_dyngen_keep`); its generator is finished once the node is kept |

The prompt seek asks nothing of the nodes it crosses, and denies at the root GEN of a generator's own context before the first node leaves. A flattened GEN is kept as it stands with a reference to its owner (`kos_dyngen_keep`), and its generator is finished once the node is kept, by the keep itself; each application enters a copy of the GEN, which opens a step of the generator again. A WIND or WITH with its thunk in flight is asked to leave like every other node, and its leave runs nothing (`kos_dynwind_leave`, `kos_dyn_with_leave`): it is kept in its phase with what it stored, the exception its thunk handles off the thread in its slot, and a copy of it takes the return of the thunk's copy. One a goal waits on is kept as a dud (`KOS_DYNF_DUD`, set by `kos_dynwind_keep` and `kos_dyn_with_keep`): a copy of it that a transfer comes to enter raises `KoskariPromptUnreachable`. A frame kept whose resume kind has a `capture` is captured in place as it is kept (`kos_dynframe_keep`): the capture takes the state's place under the capture kind, and the kind's `clear` ends the step the frame held. A leave that raises abandons the transfer, and the goal drops its payload, the continuation, with the partial template; one that waits leaves the partial template on the goal.

The **extent contract** for WIND and WITH is `kos_dyn_enter`, `kos_dyn_leave`, `kos_dyn_return_into` and `kos_dyn_wound_out`, each a switch on the node kind to that kind's own function (`kos_dynwind_enter`, `kos_dyn_with_enter` and their like), over the `KosExtent` each payload embeds (phases `KOS_EXTENT_IDLE`, `_ENTERING`, `_LEAVING`, `_LEFT`). Each kind makes its own two calls: a WIND runs its before or after aside, a WITH calls `__enter__` or `__exit__`. The contract is total and re-entrant: `enter` / `leave` answer NORMAL when discharged, REPROLOGUE when a thunk or `__enter__`/`__exit__` frame was installed, AWAIT when the call suspended, RAISE when the node's own code raised; a node in a pending phase is in flight, answers REPROLOGUE to an enter while a goal waits on its thunk, and answers NORMAL to a leave, which runs nothing: the exception its thunk handles comes off the thread into its slot (`kos_exc_slot_out`) and the node keeps its phase and what it stored, whether the thunk's frame is gone and the node is then freed or the frame is kept and the node with it. A copy made in flight answers NORMAL to its `enter`, which puts the exception its thunk handles back on the thread: the thunk's copy goes on above it and its return finishes the copy's enter or leave. `return_into` takes the returned call result off the block, advances the phase and answers whether a leave finished. `wound_out` is a winding goal telling a winder that its step is out: one that left, one whose leave failed outright, and one whose call the goal waited on failed, stands as never entered. An `enter` that fails outright leaves the node as it was, with no call in flight. The node never unlinks itself and never reads the transfer state.

### 6.4 Continuation capture and application

**Asides.** A reset's body and a shift's or an abort's handler are asides: each a Code of its own in the constant pool of the code it is written in, which the instruction carrying it runs in a frame of its own with no Function or Expression around it (JARGON.md; OPCODES.md §20). The Code records nothing about being an aside; the hardened field of the instruction that runs it is the pool's Code. The frame is made by `kos_dynframe_new_aside` over a namespace the opcode supplies: the live one for an ASIDE field, or for an ASIDE_NS field, SHIFT's, one built from the aside's spec with its closure names resolved from the live one.

**Reset.** `RESET`, `ABORT` and `SHIFT` are EXTRA rows of two fields: a tag count and an aside. Count 0 names the default tag, count 1 pops the tag from the stack, and Code construction refuses any other count. The tag is an owned `PyObject *` matched by identity; the default tag is NULL, and a popped `None` names it. `RESET` pushes a `KOS_DYN_PROMPT` carrying the tag (`kos_dyn_push_prompt`) and the body's frame above it (`kos_dyn_push_aside`), over the live namespace. The prompt holds no operands and no pc: the region's operands are in the frames above it, and the frame below already stands after the RESET. The frame on a prompt ends it; its return pops both (§2.6).

**Abort** (`kos_abort_to_prompt(ctx, prompt, aside, ns, owns_ns, payload, keep)`). `ABORT` seeks its prompt (`kos_abort_prompt`): one walk from `dyn_top`, following `skip`, offers nothing to the nodes it reaches and stops at the nearest PROMPT carrying the tag; a PROMPT of another tag is crossed, a flattened GEN is crossed, the root GEN of a generator's own context denies with `KoskariPromptUnreachable`, and no prompt raises through `kos_raise_prompt_not_found`. The handler's frame is then made, linked to nothing, and a transfer goal runs in place (`kos_xfer_goal_run`) with the prompt as seam and that frame as target; the goal is kept on the heap only if a leave pauses or fails. LEAVING takes every node above the prompt off the chain, the running frame and the reset's body frame included -- a node with a skip bit through an unlink with TRANSFER, any other through `kos_dyn_release_top`: a node carrying `KOS_DYN_CAP_WINDS` runs its leave (a WIND after thunk, a dyn-with `__exit__`, a PARAM restore), and a plain WITH, TRY or FINALLY is unlinked without running anything of its own. The region's operands stay in its frames until LEAVING unlinks them, so an after thunk or `__exit__` that raises abandons the abort and the region continues where the raise is caught. The prompt stays. ATTACHING links the handler's frame on it; its return ends the prompt and is the reset's value, as the body's would have been. The handler runs outside the region's extents: a `dyn-wind`, `with`, `try` or `parameterize` opened between the reset and the abort is not in effect for it. A shift or an abort in the handler finds the same prompt. The caller supplies the handler's namespace: `ABORT` passes the live one, revealed before the transfer since the frame that owns it is released and a frame cache would otherwise reclaim the namespace; `SHIFT` passes the one it built from the handler's spec, which the handler's frame introduces.

**Shift capture** (`kos_shift_capture(ctx, tag, &k, &prompt)`). `SHIFT` pops its tag first, so the tag is no part of the continuation, and seeks its prompt as an abort does, by the skip links: the seek's refusals, no prompt and the root GEN of a generator's own context on the way, are raised while the chain is whole. The live pc is flushed into the running frame, which then stands at the instruction after the SHIFT, and the continuation is made with a clone of the prompt as its only node. `SHIFT` then calls `kos_abort_to_prompt` with the continuation as both payload and `keep`: the abort's LEAVING keeps each node it unlinks into the template (§6.3), so the template is whole frames from the running one down through the prompt, the same content a clone of that run would have held, without the clone or the frees. The reset's body frame rests on the prompt's copy, which ends the copy of the body as the prompt ends the body. DELIVERING pushes the continuation on the handler's stack, where the handler's first instruction stores it into the handler's own namespace: k is a local of the aside's spec, so each run of the handler has its own and no cycle forms through the enclosing function's names.

**Application of a delimited continuation** (`kos_call_continuation`). Every call does the same thing; no call reuses the live chain. It checks the frame depth limit against the template's frame count above the caller's frame, clones the template in one pass (node id 0, so each application is a new set of extent instances; the pass numbers the copy's frames, links their back links and records the split points in a `KosCloneShape`), and runs a goal in place (`kos_xfer_goal_run`) with the caller's `dyn_top` as seam and the copy as target; the goal is kept on the heap only if a step pauses or fails. The apply path in the raise walk pushes the same goal through `kos_invoke_continuation`. Nothing leaves. ATTACHING and ENTERING alternate, outermost extent first (§6.2). A node of the copy with work to do as it goes on -- a frozen TRY or FINALLY, a GEN, a frame whose resume is held as a capture -- is a split point as a node that winds is, and ENTERING enters it with only the nodes outside it on the chain (`kos_dyn_enter` switches on the node kind to that kind's own function). A frozen region's exception goes back on the thread and the node records what was handled at the call, which it gives back when it leaves. A copy of an except body is therefore handling its exception again, as a generator resumed there is. ATTACHING also sets the demand marks of each piece it links (`goal_settle_demand`): a frame keeps its own mark, and its inherited mark is set or cleared from the frame now below it, so the copy is in demand where it is applied and not where it was captured. DELIVERING pushes the argument on the stack of the copy's top frame, where the shift expression's value was expected. The copy's body frame returns into the copy's prompt; that return pops both and delivers the value to the caller as any callee's return (§2.6). A continuation called from Python raises `TypeError` (`delimited_continuation_call`).

**call/cc capture** (`kos_capture_cc`). The captured chain is a copy of the whole chain from the CC node's parent to the root, made node by node with `kos_dyn_capture`. The copies keep their source node ids. `kos_dyn_capture` copies each node by its kind's clone, but for a frame whose resume kind has a `capture`: the copy holds what `capture` returns in the state's place, under the capture kind (`kos_capture_resume_kind`), and the capture's header (`KosResumeCapture`) names the kind that made it. A TRY or FINALLY handling an exception is copied with its slot frozen, holding the region's own exception: the capture walk carries the handler-visible state down from what the thread shows, and each handling region's copy takes it and gives the walk what the region displaced (`kos_exc_slot_capture`). A GEN is copied as a marker: its generator, which the copy holds a reference to (`KOS_DYNF_OWNER_HELD`), and the generator's state record.

**Application of an undelimited continuation.** `kos_chain_common_ancestor` finds the lowest common ancestor of the live chain and the captured chain by node id and phase (clones keep their source's id, so an attached clone of this captured chain counts as the same extent). The search pairs the frames of the two chains by depth from the top down and takes the first pair of one id and phase beneath which the chains mirror each other; beneath a pair it compares only the skip-bit nodes, reached by their skip links. The seam is that pair, or the top of the matching run of nodes above it. It rests on three facts: a live frame's depth counts the frames from it to its root and a template frame keeps its source's; a live node and a template node of one id have parents of one id or none, but for the root frame of a generator's span, whose parent is its GEN, a skip-bit node the search compares; a node without a skip bit changes its phase only as `dyn_top`. A pair that does not match has the seam at or below each of its nodes, and the pairing goes on from it. The search passes the live nodes the transfer leaves, the template nodes it copies, and the skip-bit nodes below the seam; under `KOS_DEBUG_PATCH_DYN_CACHES` its answer is compared with a walk of both chains to their roots. The ancestor is the seam; `kos_dyn_apply_segment` copies only the captured chain above the ancestor's counterpart, and the clone's bottom is unlinked from the captured chain. LEAVING runs the leaves of the `KOS_DYN_CAP_WINDS` nodes above the seam, ATTACHING restores the captured operand stacks of the shared nodes from the seam down to its frame (`kos_xfer_goal_apply_run` copies the template's nodes for the run at the call with `kos_dyn_apply`, and each live node takes back what its copy holds through `kos_dyn_restore`, a switch on the node kind to that kind's own function), and ENTERING runs their enters above the seam, outermost first. Before the first piece is linked, the seam's frame gets back its own demand mark as captured (`kos_dynframe_restore`), since a demand call it made in tail position may have marked it; the frames attached above it are then settled as a delimited copy's are. The chains share no node when a tail call has replaced the root frame since the capture; then the seam is NULL, the whole chain is replaced, and the copy's root inherits demand as the live root did (`kos_invoke_prepare`).

**A step in flight under capture and application.** A template is three things for a step: the stepping frame's resume, the nodes the provider put above that frame (a GEN and its span, a transform's step frame), and nothing of the provider object itself. Two verbs act on a node, and both copy. Capture creates a copy from a live node for a template: `kos_dyn_capture`. Apply creates a copy from a template's node and sets it up as a live node, in two calls: `kos_dyn_apply` makes the copy an application attaches, at `kos_invoke_prepare`, before anything leaves, copying each frame's resume by its kind's `clone`, which for the capture kind shares the capture by reference; `kos_dyn_enter` runs on a node as ENTERING reaches it, a split point at `dyn_top` with nothing above it linked, after the first ATTACHING has put the seam's run back. Each of the three functions is a switch on the node kind to a static in that kind's own file. A FRAME's enter hands its capture to the `apply` of the kind the capture names, which opens a step of the provider for the frame and answers with the live state. A GEN's enter (`kos_dyngen_enter`) asks the generator through `ki_busy`, opens its step through `ki_open`, frees a span resting in the state record with nothing of it run (its step frames marked `KOS_FRAME_STEP_COPIED` first); the record takes the root of the generator's span as the next piece is linked onto the GEN (`kos_dyn_piece_linked`, which ATTACHING calls on the node each piece goes onto, and which acts for a GEN alone: `kos_dyngen_piece_linked`). Either clears `KOS_FRAME_STEP_COPIED` on the frame beneath it, which then holds the step and finishes it at its delivery. A provider with a step open elsewhere refuses with its own error; a transform also refuses when it no longer holds the sources its capture recorded. A refusal is the failure of that node's enter, as a `before` thunk that raises is: the node comes off the chain as a copy that never went on (`goal_drop_refused`), nothing above it was linked, and the raise goes on from beneath it. A capture the restore puts back on a frame of the seam's run can refuse too, before any piece is linked, and the raise goes on from the seam.

A GEN is one extent for one step of its generator: it rests with no id between steps (`kos_dyngen_rest`), and a capture's copy keeps the id of the step it was made in. A continuation applied in the step that captured it finds the live GEN and its copy matched, and the seam inside the span. Applied in a later step from inside the generator, it finds them unmatched and the seam beneath the live GEN. LEAVING unlinks the live span, whose `dyn-wind` and `dyn-with` extents run their leave, and then the GEN, which finishes the generator. The restore gives up the step the seam's frame holds. ENTERING enters the GEN's copy, which opens the generator's step again, and then the extents of the template's span. A GEN is never the seam: the frame on it is its generator's, and code that yields makes no tail call, so that frame pairs whenever the GEN does. A continuation captured in a step of a generator that Python made is dead once that step has returned: the generator's context drops its token at each yield to Python, one made under a close included, and as a step closed while it awaits is ended (`stepper_spend`).

**Continuation signal.** A `KoskariContinuationApply` reaching `process_raise` goes to `handle_continuation_apply`, which compares the signal's target token with the context's: on a match it calls `kos_invoke_continuation`; otherwise it pushes a cc-unwind goal that leaves the chain and re-raises the signal at the boundary.

### 6.5 Transfers at a continuation boundary

A reset's body and a shift's or an abort's handler are asides: each runs in a frame of its own on the prompt, and an applied continuation's copy of the body returns to the call site as a callee does. The transfers written in them follow from that.

| Transfer | Rule | Failure |
|---|---|---|
| `break` / `continue` | `kos_dyn_find_loop` finds the nearest enabled LOOP or FOREACH, which must be in the running frame. A body, a handler, and an applied continuation's copy reach only loops opened inside them. | `RuntimeError`, "break outside loop" / "continue outside loop" |
| `return` | Returns from the body or the handler, so its value is the reset's. | -- |
| `yield` | Written in a body or a handler, refused at compile time: neither is a generator. A function defined within either yields for itself. | `SpecialError`; at run time with no GEN, `RuntimeError`, "yield outside generator" |
| `shift`, `abort` | The prompt seek is denied by the root GEN of a generator Python is stepping. | `KoskariPromptUnreachable`, operation "shift" or "abort", boundary "generator" |
| raise | Not refused. The raise walk unlinks a PROMPT like any other node, so an exception in a body or a handler propagates from the reset, and one in an applied continuation propagates from the call site. | -- |

`KoskariPromptUnreachable` derives from `KoskariContinuationError` and `RuntimeError`. Its `tag` attribute is the prompt tag, None for the default tag and for call/cc. `kos_raise_prompt_unreachable(operation, boundary, fmt)` (`dynchain.h`) raises it.

### 6.6 Winding across a yield

A yield leaves the `KOS_DYN_CAP_WINDS` and `KOS_DYN_CAP_EFFECT` nodes of the generator's span, innermost first, before the value is presented, and the step that resumes the generator enters them again, outermost first. A WIND runs its after and before asides, a dyn-with its `__exit__` and `__enter__`, and a PARAM, an `EFFECT`, swaps its cells. No node leaves the chain for good: the nodes stay the generator's.

A leave or an enter may install a frame or suspend, so both run as a transfer goal with no seam, whose target is only the part of the span cut off (below), in two phases of its own, `KOS_GOAL_WINDING_OUT` and `KOS_GOAL_WINDING_IN`. Neither runs `goal_leave` or `goal_attach`.

- **The list is mixed.** The freeze's collect lists the winders among the effects, in chain order, and answers 1 with nothing changed (`kos_dyn_gen_freeze`). `eval_yield_unfrozen` then starts the winding out (`kos_dyn_gen_wind_out_begin`).
- **Out.** `goal_wind_out` walks the list from its start (`kos_dyn_gen_wind_out_next`). Effects go out as it passes them. At a winder the span is cut just above it, so its leave runs with the chain as it stood outside the nodes it encloses and every inner effect out; the cut part is the goal's `target` while the cut exists, and one cut exists at a time. The goal records each winder's piece: the node resting on it and the registers live with it at dyn_top (`KosXferPiece`, in `KosGenState.pieces`). A leave that installs a frame makes the goal wait on the winder, as a transfer's does. A leave that fails outright is a leave done: the goal tells the winder so (`kos_dyn_wound_out`) before the failure goes on. `kos_dyn_gen_wind_left` tells the node it was wound out (`kos_dyn_wound_out`), and the node stands as one never entered, so a later enter is the ordinary one and a generator dropped while it rests frees the node without a second leave. When the last winder is left the span freezes (`kos_dyn_gen_freeze_wound`) and `eval_yield_wound` presents the value.
- **In.** A wound span rests with `effects.count` 0 (the list's length is in `wound_count`) and `frozen.top` NULL, so the install's existing tests send it to `kos_dyn_gen_install_winding` and a plain install tests nothing for it. The install attaches the span up to and including the outermost winder and pushes the goal. `goal_wind_in` runs the winder's enter, then `kos_dyn_gen_wind_attach` puts back the effects up to the next winder and attaches the next piece, until the list is used up; `kos_dyn_gen_wind_load` loads the registers recorded with the outermost winder at dyn_top, for a goal that starts with no frame live. An enter that fails outright leaves the winder as it was, never entered (`kos_dyn_enter`). A call the goal waited on that raised or whose return into the winder failed (`goal_wind_failed`) has the winder told it is out (`kos_dyn_wound_out`), and a winder whose enter completed stays entered when its rest cannot be attached. `kos_dyn_gen_wind_heal` then makes the span whole around the winder as it stands and reads no phase.
- **Delivery after the last enter.** The goal carries the sent value or the thrown exception instance as it was handed, unchained and with the error indicator untouched (`kos_xfer_goal_hand`, `kos_xfer_goal_take_entry`). A frame waiting on a resume takes a value as its delivery, any other frame on its stack. A throw goes through `KosContext_ThrowAtYield` once every effect is back in, as every throw into a generator does: a delegation in flight takes it as it is, any other frame gets it raised at the yield chained to the generator's own handled exception, if it has one (`KosContext_RaiseThrownAtYield`). No placeholder is pushed for a wound span.
- **A wind error on a throw.** An error that ends the winding in of a step that carried a throw is raised from the thrown exception (`goal_wind_in_failed`: `__cause__` the thrown exception, `__suppress_context__` set), unless it is that exception or already names a cause or suppresses its context. It is linked where the goal is given up with the error in hand: `kos_xfer_goal_abandon_stepping`, whose `failure` argument `process_raise` clears for a continuation signal, and `kos_xfer_goal_thunk_died`. A send step links nothing.
- **Who runs the goal.** A running consumer's for-each or yield-from step runs it at the step site (§6.2, "Threading"); a step through `kos_iter_installed` leaves it to the prologue's drain. A context that is not running gets the outermost winder's registers at once and `KOS_SUSP_WIND` as its suspension event, so its next entry hands the goal the sent value or the throw instead of reviving a yield. A segment's return runs the goal from the region arm of `kos_return_deliver` (`kos_eval_goal_thread`), which also rests and presents a yield whose last winder is left.
- **The goal is the generator's storage.** The allocation that holds `KosGenState.pieces` begins with one `KosXferGoal`, which the yield's goal and then the step's use in turn (`in_place`; the yield's runs through `kos_xfer_goal_run_kept`, the step's is pushed). A yield and a step allocate nothing once it is sized, and a paused goal is not moved. A winding goal given up, through `kos_xfer_goal_discard` or an abandon, empties its generator's lists (`goal_winding_died`).
- **Busy.** The generator is busy for the whole of both sequences: a `next` or a close of it from a segment raises as a re-entrant step does.
- **A plain span pays nothing.** A span with no skip-bit node takes the one-compare freeze and the plain install. The winder test is in the default arm of the collect's kind switch, so a TRY, FINALLY or PARAM costs the walk nothing for it.

Failures propagate by the ordinary raise walk from the level of the chain where they happen:

| Failure | Chain | Outcome |
|---|---|---|
| a leave raises at a yield | the node is still on the chain | the raise walks outward from the node: a handler in its body does not see it, one around it in the generator may, and otherwise it leaves through the GEN. No value is presented and the generator is not frozen |
| a refusal while the outermost batch of effects goes back | nothing entered | the span comes off its GEN again and rests |
| an enter raises at a step | the extents outside the failing node | the raise unwinds those; the pieces not attached never entered and are freed with the goal |
| close or throw at a yield | wound in first | the exception is raised at the yield and the raise unwinds; each segment runs once |
| a finalizer's close at a yield | the same, on the generator's own context | an error is reported as unraisable |
| close of a coroutine suspended in an await | never wound out | a raise at the suspension point; only the ordinary unwind runs |

Yield-from needs nothing of its own: the inner generator winds out at its yield and the outer at its emit, and a step winds in the outer, then the inner.

**A dropped generator** (`asyncgen_finalize`, `iter.c`) follows CPython's `_PyGen_Finalize` and PEP 525:

- **The hooks are read once** (`asyncgen_init_hooks`), at the generator's first step from any consumer: `__anext__`, `asend`, `athrow`, `aclose`, Python's sync `next` through the adapter, or a Koskari consumer's first step or throw. The thread's `firstiter` is called with the generator and its error fails that step; the thread's finalizer hook is kept on the generator.
- **At rest with a finalizer hook**: the generator is handed to the hook in place of a close (`asyncgen_call_finalizer`, once). An event loop schedules its `aclose` as a task, where a cleanup that awaits completes, and `shutdown_asyncgens` closes what is still live at the loop's end. An `aclose` task still waiting when `asyncio.run` ends is cancelled first, as CPython's is, and its cleanup stops at the await.
- **At rest with no hook**: closed inline at refcount zero (`KosPyAsyncGen_Teardown`). GeneratorExit is raised at the yield on the generator's own context; an error, or a suspend the close cannot honour, is reported as unraisable. A generator never started is only marked closed.
- **Closed, at rest at a yield it made in answer to the close** (`closed` set with a span resting in the state): closed inline, hook or not, as `_PyGen_Finalize` hands the hook only a generator without `ag_closed`. A second yield is reported as unraisable.
- **Left mid-await on its own context** (`asyncgen_parked`): closed inline, hook or not. Nothing can resume the abandoned step, and an `aclose` the hook scheduled would be refused as already running and lose the cleanup. A step installed on a consumer's chain is the consumer's, closed with that chain.


## 7. Tail Calls and Call Installs

### 7.1 Invocation Entry Points

- **`KosContext_Call` / `KosContext_CallArgs` /
  `KosContext_CallMethod`** (eval side): one contract in three
  argument shapes (a vector, a tuple and dict, a vector with a
  receiver), each taking `tail_call` and an optional resume. The entry
  resolves the call suite once via `KosCallable_CheckSlots` and
  dispatches through `kos_call_dispatch`: a KosCallable's install slot,
  an instance's KosCallable `__call__` through
  `KosContext_CallInstance`, or `PyObject_Vectorcall` for a plain
  Python callable. A value in hand is reported as RETURN, or handed to
  the resume when one is given.
- **`KosContext_CallInto` / `KosContext_SettleInto`**: the native
  program form. Installs a native frame carrying the resume
  (`KosContext_InstallNativeFrame`) and makes the call, or settles a
  value, from it.
- **`kos_call_push` / `kos_call_push_args`** (`eval/eval_call.c`,
  static): the CALL* opcodes' push contract over the same dispatch. A
  value in hand is pushed onto the caller's stack.
- **`Koskari_AsyncCall`** (Python boundary): the suite's `kc_pycall`
  worker, `PyObject_Call` fallback.

### 7.2 Install Slot Contract

```c
KosOpResult (*KosVectorInstallFunc)(KosContext *ctx,
    PyObject *callable, PyObject *const *args, Py_ssize_t nargs,
    PyObject *kwnames, int tail_call);
```

The install owns its frame and reports the outcome (`evaluated.h`).
RETURN carries a value in hand, unsettled, with nothing pushed. NORMAL
and POLL mean a callee frame is installed and current, through
`KosContext_InstallCallFrame` for bytecode. REPROLOGUE and AWAIT
mean the slot pushed a native frame with a resume set, through
`KosContext_InstallNativeFrame`. RESUME carries the first delivery of a
code-less frame the slot pushed, whose resume is the call's body: the
caller tail-calls it (`KosNative_StartResume`), or stages it when a
transfer goal is active. RAISE reports failure with `PyErr`
set. An install never recurses into `koskari_eval`; execution
continues in the same loop. `kos_call_dispatch` upgrades NORMAL to
REPROLOGUE when a transfer goal is active or the installed frame does
not thread, so the prologue notices the new work.

### 7.3 Tail Call Behavior

A tail call tears down the discardable extents above the live frame
first (`kos_dyn_teardown_to_frame`), the nodes that carry
`KOS_DYN_CAP_DISCARDABLE`, and is refused by any other. A
function's self-tail at simple
arity then rebinds the live namespace in place, no frame touched. Any
other function tail call takes the callee's ready frame, bound from
the window while it still sits on the live frame's block: at the
install arity the arguments steal-move off the block
(`KosFunction_ReadyFrameBlock`), any other shape binds from the vector
(`KosFunction_ReadyFrameVector`), and an owned callable reference
moves into the frame's tag either way. The ready frame is swapped for
the live frame (`kos_dyn_swap_frame_for_tail`): it takes the live
frame's depth, parent and demand marks, and the live frame is freed,
which drops what is left of the window with its block and offers the
frame to its own function's cache. An Expression's tail call resets the live frame for
reuse (`KosContext_InstallCallFrame`, `kos_dynframe_reset_for_tail`)
and refills it, as `KosContext_InstallNativeFrame` does. A KosCallable
that completes in hand keeps the caller's frame, and the RETURN after
TAIL_CALL retires it.

A plain-Python tail call completes with `EVAL_CONTROL_RETURNED()`; the handler's relay tails into `kos_eval_control_returned`, which runs `kos_eval_post_opcode_control_returned_after_hook`, which invokes `kos_dyn_return_into_top` when a WIND or WITH is current and ends in `kos_eval_delivery_done`.

**Tail calls of Python callables** are made from the caller's frame,
which keeps what the call reads: the window, and the keyword names and
the row, which belong to the frame's code. The frame is given up once
the callee has returned and before the result settles, so an awaited
result does not keep it. It is popped when it is `dyn_top` and its
parent is a plain frame (`kos_return_parent_is_plain`). A root frame is
left in place and the call still completes with
`EVAL_CONTROL_RETURNED`. With extent nodes open above the frame (a
`let` NS, etc.), or a parent that is a region, a generator or a frame
waiting on a resume, the pop is skipped and the result is delivered
through a normal `EVAL_RETURN`, so the return event routes it
(`tail_pop_py_caller` and `kos_py_tail_deliver` in
`eval/eval_call.c`).

### 7.4 Transfer Goal Integration

An install that calls a delimited continuation runs its goal in place (`kos_call_continuation`, §6.4). One that calls an undelimited continuation pushes a goal with **`kos_xfer_goal_push`** (**`ctx->goal`**, read as **`KosContext_GOAL(ctx)`**) and answers NORMAL, which `kos_call_dispatch` makes REPROLOGUE; the prologue processes it. No recursion. A continuation called while a goal is waiting (from a wind thunk, for example) pushes an inner goal whose `outer` is the waiting one; the goal step retires into the outer when the inner delivers.

### 7.5 `KosEvaluatedTypeObject`, the call suite, and Demand

**`KosEvaluatedTypeObject`** (`evaluated.h`) extends `PyTypeObject` with
the call and iter suites embedded inline. The call suite:

```c
typedef struct KosCallSlots {
  KosVectorInstallFunc kc_vinstall; // the install entry (vector shape;
                                    // tuple+dict callers are spread
                                    // centrally by kos_call_dispatch_args)
  ternaryfunc kc_pycall;            // Python-boundary call worker
  vectorcallfunc kc_pyvectorcall;   // vector variant; may be NULL
} KosCallSlots;
```

A type whose suite carries an install slot passes
**`KosCallable_CheckSlots(obj, &slots)`** (check-and-resolve in one; the
single resolve serves the whole call sequence). Adopters: Function,
Expression, BoundMethod, KosPartial, Demand, Procedure,
both continuations, Values, NativeFunction and NativeMethod (the
runtime's native functions, among them `apply`, `koskari-vars` and the
`iter-*` verbs, and the iterator types' native `send`, `throw`, `close`
and `__next__`), and the override suite of a heap subclass whose
`__call__` is a KosCallable (`kos_call_override_suites`). Python
callables fail the check and are vectorcalled.

No frame is prepared before the slot runs. The slot installs the frame
it needs, or completes in hand and answers RETURN, so the caller never
asks a callable whether it wants a frame. An install may run with no
current frame: the boundary's entry call installs at the chain root.

**Demand is an extent.** A demand call is a dynamic extent, as a
`parameterize` is, with nothing to run on entering or leaving it and no
node of its own on the chain. Two frame flags cache it, so a wait tests
the current frame and walks nothing:

- `KOS_FRAME_DEMAND`: the frame owns a demand extent. The mark is the
  frame's own. It goes with a continuation's copy of the frame, and a
  tail call leaves it on the frame that takes the place.
- `KOS_FRAME_DEMAND_INHERITED`: the frame is under an extent introduced
  elsewhere -- by a frame below, by what runs the chain (a coroutine's
  `demand()`, a close with no caller, a Python step of a provider), or
  by the step of a demand generator.

`KOS_FRAME_DEMAND_ANY` tests for either. The inherited mark is true of
where a frame stands, so each place that puts a frame on a chain sets
it, when the frame below has either mark: the frame pushes, the
generator install (`kos_dyn_gen_inherit_demand`), and ATTACHING
(`goal_settle_demand`, §6.4). A place that does not leaves the cache
stale, and a wait is then refused outside demand or allowed inside it.

A demand generator owns no extent. It is a kind of generator
(`KosPyGenType`) that runs every step in demand: `KosGenState.demand`
has its frame take the inherited mark at each install, whoever steps
it.

**Entering demand.** `demand_kos_vinstall` calls a plain `KosFunction`
through `KosContext_Call` with no resume, and the installed callee
frame is marked `KOS_FRAME_DEMAND`. Any other KosCallable (a
continuation, `apply`) is called from a native frame that carries the
mark, or in tail position with the caller's own frame marked
(`demand_wants_frame`). A value in hand that is still awaitable settles
under a native frame carrying `demand_resume` and the mark, through
`KosContext_SettleInto`, so a suspension meets the guard. A settled
value is reported as RETURN.

**Demand denial is centralized in `eval_event_await`.** When an opcode
returns `EVAL_AWAIT(v)` and `kos_eval_in_demand(ctx)` is true (i.e.
the current frame has either demand mark, or the context
`KOS_CTX_DEMAND`), `eval_event_await`:
1. `Py_DECREF`s the awaitable payload.
2. Restores context flags (`KOS_CTX_RUNNING`; clears `KOS_CTX_DEAD`).
3. With a Python await iterator stored on the context, throws a
   `KoskariSyncViolation` into it (`await_refuse_thrown`, through
   `revive_await`). A value the awaitable returns completes the await
   and the eval carries on, a stored return obligation resumed. An
   error it raises, the violation included, is raised at the await.
   One that suspends again is refused again: a fresh violation is
   thrown in at every suspension, until it returns or raises. Nothing
   closes it; an awaitable that catches and waits without end loops
   without end.
4. With no stored iterator, calls `kos_demand_set_sync_violation` and
   then `process_raise`.

The guard is a loop: a later await that suspends on the same demand
frame is refused by the same steps.

This single check intercepts all async suspension, regardless of
whether the `EVAL_AWAIT` came from an opcode, a resume, or
auto-await.

**YIELD is never denied by the demand guard.** Yielding is a synchronous
generator protocol; blocking it would incorrectly prevent generators
from yielding inside a demand context. `eval_event_yield` has no demand
check.

**No early-exit guards.** Every suspension site relies on the
centralized check in `eval_event_await`. Yield-from's Python async
await kind is already set on the frame when the denial raises, so it
takes the sync violation as a NULL delivery, as any resume takes a
failure, and releases its delegate.

`kos_vinstall_boundmethod` installs through `KosContext_CallMethod` on
the inner callable, so a `BoundMethod(Demand(fn))` flattens as
`Demand(fn)` alone does.

### 7.6 Call paths

Calls carry most of the evaluator's real complexity; an ordinary opcode
pops, computes, pushes, and threads. Every CALL and TAIL_CALL opcode
except the `*_STAR` family enters the same core, **`kos_call_invoke`**
(`eval/eval_call.c`, through `kos_call_invoke_from_handler`), which
classifies the callable and takes one of three paths; `CALL_FAST` and
`CALL_FAST_ATTR` try `kos_call_simple_install` first. The `*_STAR`
opcodes go through `kos_op_call_star` to `kos_call_push_args`. Two of
the three paths thread
straight through to what comes next; the prologue is involved only when
it has real work to do.

```mermaid
flowchart TD
    op["CALL_* handler<br/>callable + arg window on the block"]
    inv["kos_call_invoke<br/>window math, self-arg prepend,<br/>per-flags body (kos_call_invoke_impl)"]
    cls{"callable class?"}

    subgraph kos["Koskari function (exact KosFunction)"]
        gen{"yielding code?"}
        agen["bind args, build AsyncGenerator,<br/>drop window, push it on the caller's block"]
        arity{"tail flag?"}
        tail["teardown discardable extents;<br/>self-tail: rebind the live namespace in place<br/>else: ready frame swapped for the live one"]
        simple{"simple arity,<br/>args in the window?"}
        steal["ready frame: steal args off the block<br/>into the cached frame, or a fresh one"]
        general["ready frame: the formals machine<br/>into the cached frame, or a fresh one"]
        inst["frame live at pc 0;<br/>drop window residue; FN tag holds callable"]
        coop{"eval breaker up?"}
    end

    subgraph py["Plain Python callable"]
        vc["PyObject_Vectorcall on the window;<br/>drop window"]
        poa["push_or_await"]
        suite{"await suite?"}
        aframe["push the await frame uncounted;<br/>stage the awaitable for its kind"]
        aw{"awaitable and<br/>not a future?"}
        eager["eager step: __await__, send(None)"]
        done{"StopIteration?"}
        susp["store the iterator on the context;<br/>EVAL_AWAIT(yielded)"]
    end

    subgraph legacy["KosCallable (legacy install)"]
        spill["spill the window into an owned vector"]
        kcall["kos_call_push: KosCallable_CheckSlots,<br/>kos_call_dispatch"]
        slot["install slot (kc_vinstall) installs its frame<br/>or completes in hand; may set a resume or push a transfer goal"]
        pending{"goal or resume set?"}
    end

    relay["RESULT_RELAY: NORMAL → KOS_THREAD_NEXT<br/>tail call into the next instruction"]
    repro["REPROLOGUE → tail into kos_eval_prologue<br/>(poll, goal drain, resume delivery)"]
    exit["koskari_eval returns AWAIT;<br/>the caller revives on the next send"]

    op --> inv --> cls
    cls -->|KosFunction| gen
    gen -->|yes| agen --> relay
    gen -->|no| arity
    arity -->|tail| tail --> coop
    arity -->|plain| simple
    simple -->|yes| steal --> inst
    simple -->|no| general --> inst
    inst --> coop
    coop -->|no: NORMAL| relay
    coop -->|yes| repro

    cls -->|Python| vc --> poa --> suite
    suite -->|yes| aframe --> repro
    suite -->|no| aw
    aw -->|no: push value| relay
    aw -->|yes| eager --> done
    done -->|yes: push value| relay
    done -->|no| susp --> exit

    cls -->|KosCallable| spill --> kcall --> slot --> pending
    cls -->|"instance whose __call__ is a KosCallable:<br/>kos_call_invoke_instance, no spill"| inv
    pending -->|no: NORMAL| relay
    pending -->|yes| repro
```

Every call of a KosFunction, from the opcodes, from Python, or for a
generator, gets its frame from one place: the **ready frame** core in
`func.h` (`KosFunction_ReadyFrameBlock`, `KosFunction_ReadyFrameVector`,
`KosFunction_ReadyFrameTuple`, one entry per argument source). The core
takes the function's cache head (`kos_function_frame_take`), else a
fresh frame over a template copy (`kos_function_frame_fresh`); binds the
arguments into its namespace by their shape (slot steal from the block,
slot store from a vector, or the formals machine); stores the function
into its own slot when the body names it (`KosFunction_StoreSelf`, the
slot known from the spec at construction); and tags the frame with the function
(`kos_function_frame_tag`), so the frame's release offers it back
(`KosFunction_CacheFrame`, up to `KOS_FRAME_CACHE_MAX` per function,
each reset to template state). A bind that fails midway hands the frame
back through the same offer (`kos_function_frame_return`), so no caller
sees a half-bound frame. The frame is ready for
`kos_dyn_push_ready_frame`: parent NULL, depth 1, pc at the code's
entry, stack empty. What it becomes is the caller's last step: pushed
(the call core, `KosFunction_Install`), swapped for the live frame (a
tail call), held by a `KosCoroutine` (the Python entries), or held as
the resting span of a new `AsyncGenerator` (`KosAsyncGen_NewFromFrame`)
when the code yields.

| Path | What is pushed where | Threads or bounces |
| ---- | ---------------- | ------------------ |
| **Koskari function, plain call** | The ready frame above the caller; the caller's return address is its own saved pc. A simple call with its arguments in the window (`kos_call_simple_install` in the CALL_FAST handlers, the window arm of `kos_call_invoke_impl`, `kos_call_invoke_self_steal` for an out-of-band receiver) steal-binds them off the block (`KosFunction_ReadyFrameBlock`); every other shape binds from the vector in `KosFunction_InstallCall` (`KosFunction_ReadyFrameVector`). | Threads into the callee's first instruction. Bounces only when the eval breaker is up (`kos_call_installed`, §1.6). |
| **Koskari function, tail call** | Extents above the live frame are torn down first. A self-tail at simple arity rebinds the live namespace in place; any other tail call swaps the callee's ready frame, steal-bound from the window at the install arity and bound from the vector otherwise, for the live frame (`kos_dyn_swap_frame_for_tail`), which goes to its own function's cache. | Threads, the same cooperation point. |
| **Koskari generator function** | No frame on the chain: the ready frame becomes the resting span of a new `AsyncGenerator` (`KosAsyncGen_NewFromFrame`), which is the call's value on the caller's block; the GEN node appears at the first install. The frame keeps its tag and returns to the cache at exhaustion. A generator function's install arity is -1, which keeps it off the plain steal-install arm. At its simple arity with its arguments in the window it takes an arm of its own, which steal-binds the ready frame; every other shape binds in `KosFunction_InstallCall`, which tests `KosCode_YIELDS` after the bind. | Threads. |
| **Python callable, sync result** | The result on the caller's block. A future is pushed as a plain value; only an explicit `AWAIT` awaits it. | Threads. |
| **Python callable, awaitable result** | The eager step runs `send(None)` once. Immediate completion pushes the value; a yield stores the iterator on the context. | Immediate completion threads. A yield is not a bounce: `koskari_eval` returns `AWAIT`, the coroutine yields to the event loop, and the revive delivers the awaited value through the Python resume slot into the prologue (§8.1). |
| **Native KosCallable** (`partial`, `demand`, the koscallable natives) | The window is spilled so the legacy steal-first ordering holds, then `kos_call_push` resolves the call suite and runs the install slot through `kos_call_dispatch` (§7.1, §7.2). An attribute call whose method slot says the method is a `demand` over a Koskari function installs that function's ready frame as a demand frame instead (`kos_call_method_known`). | Threads when the install left no resume set and no goal active. Bounces when it set a resume or pushed a transfer goal, since the prologue is where those are delivered. |

The return side mirrors it. A callee's `RETURN` into a plain bytecode
parent retargets the live registers, pushes the value, and threads the
parent's next instruction; into a resume-carrying parent it tail-calls into
the resume by `RESUME_HOP`; only the shapes that need an unwind take
the general path inside `kos_return_deliver` (§2.6). The CPS entries the
natives use,
`KosContext_Call` and `KosContext_NextResumeRequest`, thread a value
that is in hand straight into the resume and stage through `DISPATCH`
only for an unsettled value or a cold start (§8.2).

---

### 7.7 Frame depth limit

Frame depth is bounded by the process-wide `kos_frame_depth_limit`
(`eval.h`), not by Python's recursion limit. It defaults to
`KOS_FRAME_DEPTH_DEFAULT` (10000; 1000 under Emscripten) and
`koskari.lib.set_frame_depth_limit` sets it from 1 up to
`KOS_FRAME_DEPTH_MAX` (65535, the width of the depth field; 2000 under
Emscripten), both in `dynchain.h`. Each FRAME node carries `depth`
(`KosDynFrame_DEPTH`): the enclosing frame's depth + 1, the root at 1, a
`uint16_t`. Koskari frames use no C stack, so Python's own guard never
sees them; each `koskari_eval` entry is checked against the eval nesting
limit (`kos_eval_check_nesting`, `kos_eval_nesting_limit`) and against
Python's guard (`kos_recursion_enter` / `kos_recursion_leave`, per
version in `compat_3*.h`, reading the thread state passed to them).

**`kos_eval_check_frame_room(ctx, base, count)`** (`eval.h`, one load and one
compare) is asked before a frame installs or a segment carrying frames is
attached; on refusal it sets `RecursionError` and returns -1, so the error
raises into the caller's frame like any other exception. Sites:
`kos_dyn_push_frame` (checks itself), the steal-install arms of the call
core before they take a frame (`kos_dyn_push_ready_frame` cannot fail by
contract), `KosFunction_InstallCall` after the bind (a refused ready frame
is freed back to its function's cache), the code-less frame reuse in
`KosResumeFrame_Install`, `kos_dyn_push_aside` (a reset's body and a
wind's segments), `kos_invoke_prepare`,
for both ways a continuation is called (the captured chain's
frame count above the caller's frame for a delimited continuation, or above
the seam's frame for an undelimited one, before anything moves), both
generator installs (a resume that would not fit raises at the request, as
Python's `next()` does, with the generator left suspended), and the take
of a fresh coroutine (`coro.c`). An await frame
is pushed without the check
(`kos_await_frame_install`). A continuation's copy is numbered by the
pass that makes it (`kos_dyn_apply_segment`, from the depth the invoke
computed), and a generator install renumbers its span
(`kos_dyn_renumber_frames_counted`).

---

## 8. Resume Paths

Reads and writes of the context's suspension tag go through the macros **`KosContext_SuspensionEvent`**, **`KosContext_SetSuspensionEvent`**, and **`KosContext_ClearSuspensionEvent`** in **`eval.h`** (backed by **`KosContext.suspension_event`**). The diagram below uses the field name as a shorthand.

```mermaid
flowchart LR
    subgraph events["SUSPENSION_EVENT"]
        AWAIT
        YIELD
        WIND
        NONE
    end
    subgraph revives["Revive function"]
        revive_await["revive_await"]
        revive_yield["revive_yield"]
        take_entry["kos_xfer_goal_take_entry"]
        no_revive["(none)"]
    end
    AWAIT --> revive_await
    YIELD --> revive_yield
    WIND -->|"send value or throw"| take_entry
    NONE -->|"no send value, no throw"| no_revive
    NONE -->|"send value or throw"| revive_await
```

### 8.1 Suspension Event → Revive

| `SUSPENSION_EVENT` | Revive function | Behavior |
|--------------------|-----------------|----------|
| `KOS_SUSP_AWAIT` | `revive_await` | Push send_val, complete pending WITH exit if applicable. |
| `KOS_SUSP_YIELD` | `revive_yield` | Push send_val onto stack. |
| `KOS_SUSP_WIND` | -- (`kos_xfer_goal_take_entry`) | A generator installed on a context that is not running, up to its outermost winder: the winding goal takes the sent value or the thrown exception and delivers it after the last enter (§6.6). |
| `KOS_SUSP_NONE` | -- with no send value and no throw; `revive_await` otherwise | Fresh start. A send value or a throw on a context with no suspension tag takes the `revive_await` path. |

YIELD_FROM emits only YIELD or AWAIT: an emitted yield leaves a drive kind set on the delegating frame, an await on a delegate's step leaves the element kind set. There is no `KOS_SUSP_YIELD_FROM` or `revive_yield_from`; the revive delivers to whichever resume is set.

If `throw_typ`/`throw_exc` are set: `revive_yield` hands the exception to a resume whose kind names a throw kind (`KosContext_ThrowAtYield`, a GeneratorExit included) and continues in `KOS_MODE_NORMAL`, or the same call raises it at the yield, chained to the generator's own handled exception if it has one, and the revive yields `KOS_MODE_EXCEPTION`; `revive_await` throws into a stored Python await iterator first, and otherwise calls `PyErr_SetObject` and yields `KOS_MODE_EXCEPTION`, which triggers `process_raise` at entry.

### 8.2 CPS resumes

A **resume** is C code that receives one delivery on a frame instead
of implementing an opcode: the `fn` of a `KosResumeKind` set on a
frame (`resume_kind`, `resume_state`), invoked exactly once with the
value the operation produced, or with NULL and an exception set when
it failed. The kind is one static record per resume function holding
its name, `fn`, and its lifecycle: `clear` for a teardown with no
delivery coming, `steps` (the kind waits on a step of an iterator) and
`abandon`, which tells the iterator that a step given up with no
delivery is over, `clone` for a continuation capture and a transfer
restore, `capture` and `apply` for a kind whose state a copy cannot
stand for (a kind with neither `capture` nor `clone` refuses by its
name), `throw_kind` for a throw
into the halt, `settle` (1 when the delivery is settled before `fn`
sees it, 0 when it is data and arrives as it is), and `traverse` for
a state that owns a Python object. Two shapes exist. A **step resume**
lives on a code-less frame the consumer installed: the **map step**
and the **filter step** (`transform/`) are each a short chain of
resumes (fetch, invoke, verdict) carried by which resume is set on the
step's frame, with the step object as `resume_state`. A **halt
resume** lives on a bytecode frame halted inside an instruction: the
for-each step on the loop's frame, a next request owning its iterator,
the acquire kinds of the ITER instructions and `PUSH_FOREACH`, the
collector's kinds, and the yield-from kinds owning their delegate. Apply
forwards the call with no resume, except that an argument list the
collector takes is collected on a native frame, which then makes the call
(`KosContext_CollectCall`). Demand sets
`demand_resume_kind` on a native frame marked `KOS_FRAME_DEMAND`, for an
awaitable in hand (`KosContext_SettleInto`) and for the Python-boundary
entry call.

The kind's `settle` is what the delivery step reads: a settling kind
never sees an unsettled value, and an as-is kind takes its delivery
as it is (a delegate's yielded awaitable, a for-each element, a next's
element are data). A continuation clone copies the state through the
kind's `clone` (`kos_resume_clone_object` on the next kinds, a shared
pointer on the for-each step, procedure and demand kinds, a new reference
to the delegate on the yield-from kinds), or holds what the kind's
`capture` returns in the state's place (every provider step kind: the
state is the transform, and what the step holds between its resumes --
the value in flight, the position, a row being filled -- is on the
transform, so the capture records it with the transform's sources and
`apply` puts it back and opens the step; `iter_pending_kind`, whose
record wraps a waiting request's kind and state, captures and applies
through the kind it wraps), or refuses by the kind's name when the
kind has neither; a frame
freed, cached or reset with its resume still set runs the kind's
`abandon`, when the frame has a step open, and then its
`clear` (`kos_transform_step_clear` on the provider kinds, releasing
the record's busy mark and pending value; the next kinds finish the
provider as not exhausted in `abandon` and release the iterator in
`clear`; the yield-from kinds close the delegate in `abandon`). A frame
holding a capture is of the capture kind, which has no `abandon` and
whose `clear` releases the capture. A bytecode frame's delivery is always the
pending slot, never its operand stack: the revive, the generator
install, and the flattened step route a sent value there when the
frame is waiting, and the delivery step pops a stack only on a
code-less frame. Every installer that would thread into a
just-installed frame asks `kos_frame_threads` first; an iteration
install hands a halted bytecode frame to its resume by tail call
(`kos_iter_installed`), and a call install answers REPROLOGUE.

#### The prototype

A resume and an opcode handler have the same prototype:

```c
typedef KosOpResult (KOS_PRESERVE_NONE *KosThreadFn)(
    KosContext *ctx, void *arg, PyObject *value);
```

`arg` is the step's own state (a resume's state pointer, a handler's
own `KosOp`), and `value` is the delivery, NULL when there is none. One
prototype is what lets a resume tail-call a handler and a handler
tail-call a resume: musttail refuses a tail call between functions of
different prototypes, so everything that `TAILCALL` may reach has this
shape. A resume that is a direct `TAILCALL` target is `KOS_NOINLINE`
(gcc otherwise inlines it into its caller and cannot honor the tail
call inside it).

The state pointer is borrowed when the kind's `clear` is NULL (the
for-each step, procedure and demand kinds). A kind whose state owns a
reference (the next kinds' iterator, a yield-from delegate, a staged
transform step's hold on its transform) releases
it in `clear`. A continuation capture refuses no frame. A kind whose
state no continuation can hold, an await's, answers a dud for its
`capture` (`kos_resume_dud_capture`), and applying the continuation
raises by the kind's name, at the frame's enter or at the restore of the
seam's frame. Every kind has a `capture` or a `clone`.

#### The entries

```c
KosOpResult KosContext_Call(
    KosContext *ctx, PyObject *callable, PyObject *const *args,
    Py_ssize_t nargs, PyObject *kwnames, int tail_call,
    const KosResumeKind *resume, void *state);

KosOpResult KosContext_NextResumeRequest(
    KosContext *ctx, const KosIterRequest *req,
    const KosResumeKind *resume, const KosResumeKind *async_resume,
    void *state);
```

An entry does the operation and reports what happened; the calling
resume, which has the `KosThreadFn` prototype, decides where control
goes by ending in **`RESULT_ENTRY(ctx, r, resume, state)`**:

| the entry reports | meaning | `RESULT_ENTRY` does |
|---|---|---|
| `RETURN val` | a settled value in hand, no resume set | `RESUME_HOP(resume, ctx, state, val)` |
| `NORMAL` | a callee (or a generator's frame) is installed and current, resume set on the caller | `KOS_THREAD_NEXT` into the callee's first instruction |
| `RESUME val` | resume set; the live frame's resume takes the delivery (exhaustion as NULL with `StopIteration` pending, or a frame halted on its own resume) | tail into `kos_eval_resume_live` |
| `REPROLOGUE` | the value still needed settling: one eager step ran, the outcome is staged, resume set | return to the trampoline |
| `AWAIT` | a genuine suspension, resume set | return to the trampoline |
| `RAISE` | failure before anything was in flight, no resume set | return to the trampoline |
| `FATAL` | internal fault | return |

`KosContext_Call` with `resume == NULL` relays the install's result
untouched, `tail_call` included; that is what partial, demand, values,
the `__call__` override suite, and the WITH and WIND node
calls use. `NextResumeRequest` requires a resume, and takes a second for
a step of the async protocol: the next instructions pass the pair for
their arity, and `KosContext_NextResumeSite` is the same request from
what a cache slot keeps. `KosContext_NextResume(ctx, iter, resume,
state)` classifies the iterator and makes the request in one call.

#### Delivery

A delivery reaches a resume by one of three routes:

- **Tail call from the producer.** A settled value in hand at an entry
  (above), a bytecode callee's `RETURN` into a resume-carrying parent
  (`kos_return_deliver`'s resume arm takes the resume pair off the
  parent, retargets to it with `eval_frame_return_retarget`, and hops,
  §2.6), and a step's own phase hops (filter's fetch, invoke, verdict)
  all go through **`RESUME_HOP(kind, ctx, state, value)`**: a tail call that is also a cooperation point, which stages
  through `DISPATCH` instead when the eval breaker is up, so a chain of
  resumes with no instruction between them still sees a signal or a GIL
  request.
- **The pending slot.** `DISPATCH(kind, ctx, arg, value)` stages a
  delivery for the prologue: it sets the resume on the current
  frame, stores the owned value in `KosContext.pending_value`, and
  tails into `kos_eval_prologue`. The prologue polls if the breaker is
  up, then its delivery step (`eval_step_resume_take`, then the tail
  call in `KOS_PROLOGUE_DELIVER`) takes the slot, clears the resume,
  classifies the value, and invokes the resume; a staged delivery with
  no pending exception and no goal active is the first thing the
  prologue checks. The slot is live transit only:
  `KosContext_EvalExit` moves a live slot onto the frame
  stack, a pending exception drops it, and instruction dispatch never
  starts over one. Besides a hop that
  found the breaker up, the slot carries the unsettled-value path
  (`KosContext_SettleStage`), an awaited value at revive, and a frame
  return into a resume-carrying parent that the tail-call arm declined.
- **The frame stack, as storage.** A frame return into a
  resume-carrying parent that does not fit the tail-call arm and an
  awaited value at revive are staged in the slot or pushed onto a
  code-less frame's own stack, and the delivery step pops from the
  stack when the slot is empty.

Whichever route, the resume sees a **settled** value: a delivery that
still needs awaiting is settled by the delivery step
(`KosContext_SettleStage`, one eager step, or a real suspension with
the resume set again) before the resume runs. Consumers never classify.

Failure reaches a resume through the same channel a value does. NULL
with `PyErr` set means the delivery failed, reported the way a
`PyObject *` API reports failure to its caller.

One rule delivers it. The live frame's resume is first at every
level: the raise walk answers `EVAL_RESUME(NULL)` when the live frame
has a resume set, at entry and after every pop or generator teardown
that reveals one, and never calls a resume itself. A thread caller
relays the answer into the resume by tail call; the trampoline stages
one a plain caller returned for the prologue's delivery step (§2.3),
which also offers a pending exception to the live frame's resume
before the pending-exception phase runs. Either way the resume runs
against a settled chain and may do anything a resume handed a value
may do -- thread on with `RESULT_ENTRY` or `RESUME_HOP`, complete the
frame with `RESULT_FRAME_RETURN`, or return `EVAL_RAISE` to decline.

Every raise ingress converges on `process_raise` (§4.1). Declining
re-raises with the resume already cleared by the delivery, so the
walk re-enters from the same `dyn_top`, finds no resume set, unwinds
as it always did, and cannot loop.

Every frame with a resume is eligible, bytecode or code-less. A CPS
step frame is code-less by construction (`KosResumeFrame_Install`). A
resume set on a frame carrying bytecode is a yield-from kind, a
for-each step, a next request, an iterator acquire or a collector's
kind, set on the frame that halted; each
takes a NULL delivery with an error pending as a failure and declines
or handles it by its own contract.

Declining and never setting a resume are observationally identical,
which is why `map`, `filter`, `starmap`, `dropwhile` and `islice` need
no code for failure beyond the decline: their NULL branches return
`kos_transform_decline`, which sets the step frame to return to the
transform's cache and answers `EVAL_RAISE`, and the failure reaches the step's consumer through its
frame's resume, which owns the conversion (a raised `StopIteration` is
exhaustion). That conversion is for a provider's source running out; a
`StopIteration` or `StopAsyncIteration` escaping a generator body never
reaches a consumer's resume as itself, because the raise walk converts it
to `RuntimeError` with the original as cause where it crosses the
generator's GEN node (`kos_dyngen_convert_escaping_stop`, PEP 479 and
PEP 525), ahead of the flattened consumer, the Python iterator adapter
and the async-generator stepper alike; `coroutine_settle` does the same
for a coroutine. A provider that must act on its source running out handles
that NULL instead -- `batched` completes its frame with the short final
batch, `zip-longest` files the fill value and tail-calls back into its row
walk, a strict `zip` checks that the later sources ended too, and
`pairwise` drops its held element.

`KosContext_NextResume`'s `KOS_IREQ_EXHAUSTED` arm sets the supplied
resume, sets `StopIteration`, and answers `EVAL_RESUME(NULL)`, so
immediate exhaustion and in-flight exhaustion reach the resume through
that one channel.

#### Frame slots and the frame cache

The frame arm carries `resume_kind`, `resume_state`, and `cache_slot`;
the kind's name is what a capture refusal message reports. A step frame completes
through `KosNativeFrame_ReturnToCache(ctx, value, &cache)`, which signals
`RETURN` and flags the frame to be stored, stripped inert, into the
consumer's one-frame cache when the return path frees it;
`KosResumeFrame_Install(ctx, kind, state, &cache)` reinstalls the cached frame
for the next step in place of a fresh allocation. `kos_dynframe_free`,
`kos_dynframe_cache_inert` and `kos_dynframe_reset_for_tail` all go
through `kos_dynframe_clear_resume`.

Python-adapter evals (`iterate.c`) run a provider's work in a durable
context exposed through the suite's `ki_pyctx`, recycled between
completed steps when `ki_pyctx_recyclable` is set; the map and filter
carry recyclable durable contexts.

---

## 9. Play-by-Play Scenarios

### 9.1 Scenario: Simple Call and Return

1. Entry: `send_val == NULL`, `SUSPENSION_EVENT == NONE` → `KOS_MODE_NORMAL`.
2. Transfer: no goal → skip.
3. Prologue (`kos_eval_prologue`): nothing staged, no pending exception, no goal → take the record at `ctx->pc` and tail-call its handler.
4. The chain reaches a CALL handler. It calls the call core (`kos_call_invoke`, §7.6), which preps and installs the callee frame and returns NORMAL with the callee's first instruction at `ctx->pc`; the handler's `RESULT_RELAY` tail-calls into it. No return to `koskari_eval`.
5. The callee runs by tail calls until RETURN. With `DYN_TOP == FRAME` and a plain parent frame, `kos_return_deliver`'s plain arm (**`eval_plain_return`**) retargets live registers inline, frees the callee, pushes `val`, and `KOS_THREAD_NEXT` tail-calls the caller's next instruction. Still no return to `koskari_eval`. (Chains needing an unwind go through **`eval_event_return_unwind`**'s transition walk inside `kos_return_deliver`; other parent kinds through **`eval_parent_return_deliver`**.)
6. A cooperation point that finds the eval breaker up (a `CONTINUE`, a frame install) tails into `kos_eval_poll` instead of threading; it polls and threads again (§1.6). A resume hop stages its delivery and tails into the prologue, which polls first.
7. Caller runs until **top-level** RETURN (no parent): none of `kos_return_deliver`'s plain arms fit, **`eval_event_return`** marks the context DEAD and the result terminal, and the chain returns it to `koskari_eval` (the caller receives `KOS_RES_RETURN`).

### 9.2 Scenario: Exception and Local Handler

1. Opcode fails, sets PyErr, and ends in `RESULT_RAISE()`.
2. `kos_eval_raise` runs `process_raise`.
3. `kos_dyn_unwind_raise` finds the TRY region, sets handler_pc, clears PyErr for the handler, returns `EVAL_REPROLOGUE()`.
4. `process_raise` returns `EVAL_REPROLOGUE()`.
5. The prologue runs; the next instruction is the except block.

### 9.3 Scenario: Continuation Call (Own Token)

1. Python calls `cont(value)`. Cont raises `KoskariContinuationApply` targeting this context.
2. `PyErr_Occurred()` at the next prologue (or after the opcode). `process_raise` runs.
3. `handle_continuation_apply` sees its own token: fetches continuation and value, clears PyErr, calls `kos_invoke_continuation(ctx, ...)`.
4. `kos_invoke_continuation` checks the frame depth limit, clones the captured chain, takes `dyn_top` as the seam (delimited) or finds the common ancestor (undelimited), and pushes a goal (§6.4). `handle_continuation_apply` answers `EVAL_REPROLOGUE()`.
5. The prologue's drain (`kos_eval_drain_goal`) processes it: LEAVING unlinks down to the seam (after thunks and dyn-with `__exit__`s run as frames, the goal waiting on each until it returns; a delimited call's seam is `dyn_top`, so nothing leaves), ATTACHING and ENTERING alternate, a piece at a time, outermost extent first, and the last piece sets the resume pc; DELIVERING pushes the value, or stages it in the pending slot when the frame delivered to carries a resume the restore put back (the frame was waiting on a delivery when it was captured, and the value is that delivery).
6. Execution resumes at the captured pc with the value on the stack.

### 9.3.1 Scenario: reset, shift, and two calls of k

Source shape: `(+ 1 (reset (* 2 (shift k (+ (k 3) (k 4))))))`.

1. `RESET` (count 0) pushes a PROMPT with the default tag and the body's frame above it. The body pushes `2`.
2. `SHIFT` (count 0): `kos_shift_capture` finds the prompt and makes `k` with a copy of the prompt as its template; `kos_abort_to_prompt` makes the handler's frame and runs a goal with the prompt as seam.
3. The goal step: LEAVING unlinks the body frame, with its `2`, and keeps it as the template's top; the prompt stays. ATTACHING links the handler's frame on the prompt and DELIVERING pushes `k`, which the handler's first instruction stores.
4. `(k 3)`: `kos_call_continuation` clones the template and runs a goal in place with the handler's `dyn_top` as seam. ATTACHING attaches the copy, prompt and body frame, above the handler's frame and DELIVERING pushes `3`. The copy runs `(* 2 3)` and returns; its parent is the copy's prompt, so the frame and prompt pop and `6` is delivered to the handler's frame as a call's return.
5. `(k 4)` does the same with a second copy and delivers `8`.
6. The handler computes `14` and returns. Its parent is the reset's prompt: the handler's frame and the prompt pop, and `14` is the RESET's value.
7. The outer `+` produces `15`.

### 9.4 Scenario: Nested Continuation During Transfer

1. A goal is waiting on a wind whose after thunk is running (the wind is its frontier, marked `KOS_DYNF_GOAL_WAIT`).
2. The thunk calls a second continuation. `kos_invoke_continuation` pushes an inner goal; the outer keeps waiting.
3. The inner goal proceeds to delivery on the chain above the frontier; a delimited inner call returns its region's value to the thunk, which then returns.
4. The thunk's return finishes the wind's enter or leave (`kos_dyn_return_into`); `dyn_top` is the frontier again, and the goal step resumes the outer goal where it left off.
5. Had the inner LEAVING unlinked the wind the outer was waiting on (an undelimited inner whose common ancestor lies below it), ATTACHING would have freed the outer goal along with the extent it was moving through.

Tests: `TestDelimitedTransferNested` in `tests/compile/specials/test_continuations.py` and `TestDynWindContinuations` in `tests/compile/specials/test_dyn_wind.py`.

### 9.5 Scenario: AWAIT Suspend and Resume

1. The AWAIT opcode relays `kos_await_dispatch`. The eager step (`KosContext_EagerStepAwaitable`, `eval/eval_await.c`) stores the `__await__` iterator in `py_await_iter`; a suspension answers `EVAL_AWAIT(val)`, and `eval_event_await` calls **`KosContext_SetSuspensionEvent(ctx, KOS_SUSP_AWAIT)`** and marks the result terminal. Evaluator exits.
2. The caller (e.g. KosCoroutine.send) awaits the awaitable, gets result.
3. The caller calls `koskari_eval(ctx, NULL, result, NULL, NULL)`.
4. Entry: `SUSPENSION_EVENT == AWAIT`, `send_val != NULL` → `revive_await(result, ...)`.
6. `revive_await` pushes result onto stack and calls `kos_dyn_return_into_top`, which completes a pending WITH exit.
7. Mode = NORMAL. Loop continues; next instruction consumes the awaited value.

**Throw resume (`throw_typ` / `throw_exc` non-NULL):** When **`KosContext_PythonAwaitIter(ctx)`** is set, `revive_await` calls `throw` on that iterator before installing `PyErr` for the VM. If the iterator completes (`StopIteration`), the completion value is staged like a normal send resume (**`KosContext_PythonResumeSet`** / stack push). If `throw` returns a new object, `revive_await` returns `EVAL_AWAIT(val)` and eval stops again (second suspend). If `throw` fails or leaves an exception, `KOS_MODE_EXCEPTION` runs `process_raise`. With no stored await iterator, the revive sets the exception (`PyErr_SetObject`) and takes the same path.

### 9.6 Scenario: YIELD Suspend and Resume

1. Generator is running; frame's parent is GEN. `YIELD` pops its value and tail-calls **`kos_yield_deliver`**.
2. **`kos_yield_deliver`** asks **`kos_dyn_yield_gen`** for the frame's GEN (§6.5) and runs **`eval_event_yield`** → **`kos_dyn_gen_freeze`**: the dynchain above the GEN leaves the chain into the generator object's state, and the GEN rests there with it. A span holding a `dyn-wind` or a `dyn-with` is wound out first and the value is presented when the last leave has returned (§6.6). A flattened GEN (one with a parent) delivers to its consumer; a root GEN's result is marked terminal and returned as `EVAL_YIELD(val)`.
3. If the live frame carries a resume (a for-each step, a next request, a yield-from waiting on its delegate): **`eval_event_yield`** hands the value to it via **`iter_deliver_to_resume`**, which answers `EVAL_RESUME(val)`, and `kos_yield_deliver` tail-calls **`kos_eval_resume_live`**, which enters the resume. No boundary is visible to the caller. Yield-from's emit kind re-emits the value as its own yield (a fresh YIELD event that freezes the delegating GEN and delivers onward), so nested stacks compose to arbitrary depth. Otherwise (the caller of `koskari_eval` consumes the generator) **`KosContext_SetSuspensionEvent(ctx, KOS_SUSP_YIELD)`** and return `EVAL_YIELD(val)`.
4. The caller (e.g. Python generator `send`) receives `KOS_RES_YIELD` and `val` in the root case; later calls `koskari_eval(ctx, NULL, send_val, NULL, NULL)`.
5. Entry: `SUSPENSION_EVENT == YIELD`, `send_val` provided → `revive_yield(send_val, ...)`.
6. `revive_yield` pushes `send_val` onto the stack. Mode = NORMAL. Loop continues; next instruction runs with the sent value on the stack. A wound span's context was left with `KOS_SUSP_WIND`: its entry hands the value to the winding goal, which delivers it after the last enter (§6.6).

### 9.7 Scenario: Tail Call

1. A TAIL_CALL handler calls the call core with `KOS_CALL_TAIL`. For an exact non-yielding KosFunction the core binds the arguments from the still-intact window, resets the frame in place (code, ns, stack, pc = 0), and returns NORMAL; a self-tail at simple arity with a private namespace rebinds the live namespace without even a reset.
2. The handler's `RESULT_RELAY` tail-calls the new function's first instruction in the same frame.
3. A plain-Python tail call instead calls from the caller's frame, pops that frame once the callee has returned, and completes with `EVAL_CONTROL_RETURNED()`; the relay tails into `kos_eval_control_returned` → `kos_eval_post_opcode_control_returned_after_hook` → `kos_dyn_return_into_top` runs when a WIND or WITH is current, then `kos_eval_delivery_done` (`EVAL_DISPATCH()` for a plain frame, else `EVAL_REPROLOGUE()`).

### 9.8 Scenario: Transfer Goal Step Fails

1. A goal is being processed. A leave or enter answers RAISE (a thunk raised synchronously, `__exit__` refused, the seam went missing).
2. **Foreign cc-unwind delivery:** from the context's root the delivery prepares the boundary raise, which sets `ctx->terminal`; `kos_eval_drain_goal` and `kos_eval_goal_thread` return a RAISE with `terminal` set as it stands; no second `process_raise`.
3. **Ordinary failure:** `process_raise` frees the goals not waiting on a live thunk and runs `kos_dyn_unwind_raise`. `EVAL_REPROLOGUE()` continues the loop when a handler applies; `EVAL_RAISE()` propagates when unhandled.
4. **Async unwind during abandonment:** when the raise walk pops an extent whose exit is async, `process_raise` tags `KOS_SUSP_AWAIT` and the `EVAL_AWAIT` reaches the caller; the revive returns into the node, which finishes its leave, and the walk continues.
5. **Thunk bytecode raise** under a waiting goal: the goal stays while the thunk's frame is above its node. A raise the thunk catches leaves the transfer going; one that leaves the thunk frees the goal when the raise walk unlinks the node it waits on (`kos_xfer_goal_thunk_died`).
6. The chain is left wherever the goal step got to; no rollback to the call site.

### 9.9 Scenario: Ctrl-C during a tight bytecode loop

1. User runs a long Koskari loop (for example the CLI REPL evaluating many forms).
2. The SIGINT arrives; CPython's C-level handler sets the signals-pending
   bit in the eval breaker.
3. The loop's next `CONTINUE` finds the breaker up and tails into
   **`kos_eval_poll`**.
4. **`Py_MakePendingCalls()`** runs the Python handler, which converts the
   pending **SIGINT** into **`PyErr`** (typically **KeyboardInterrupt**);
   the poll tails into the prologue.
5. The prologue's pending-exception step runs **`process_raise`**; if no handler catches it, the result is marked terminal, `EVAL_RAISE()` returns to `koskari_eval`, and the caller sees the raise.
6. Had another thread been waiting on the GIL instead, the same point
   would have found the drop-request bit up and the poll would have
   yielded it with a paired **`Py_BEGIN_ALLOW_THREADS` / `Py_END_ALLOW_THREADS`** (see §1.6).

---

## 10. Summary Table: Modes and Outcomes

| KosEvalMode | Source | Outcome |
|-------------|--------|---------|
| NORMAL | Fresh start, resume w/o throw | Continue to dispatch |
| EXCEPTION | throw on resume, revive throw | process_raise (unified ingress) → handler / AWAIT / RAISE |
| AWAIT / YIELD / RAISE | (No longer used as KosEvalMode values) | -- |

---

## 11. VM Structures and C API Reference

Merged from the former `design/interpreter/evaluator.md`: the data-model
companion to the control-flow sections above. The KosCoroutine type and
`KosCoroutine_NewFromCode` (the Python-facing entry that creates a
coroutine from code+namespace) live in `coro.c`/`coro.h`; driving a
KosCoroutine (send/await) invokes `koskari_eval()` from coro.c. For the
numbered execution invariants list, see
[interpreter/execution-invariants.md](interpreter/execution-invariants.md);
for the combined master reference, see
[INVARIANTS-AND-CLARIFICATIONS.md](INVARIANTS-AND-CLARIFICATIONS.md).

### Design Philosophy

Koskari's evaluator implements:
- **Delimited multi-shot continuations** (reset/shift/abort, tagged prompts; the reset's body and a shift's or an abort's handler are asides run in frames above the prompt, a shift or an abort leaves the region before its handler runs, and a shift keeps the nodes it leaves as its continuation, §6.4)
- **VM-native dynamic wind/unwind hooks** (bytecode blocks, not Python callables)
- **Flattened async execution**
- **Unified dynamic chain** for all control flow concerns
- **Eval-owned iteration-node staging** where frame crossing (unwind/pop) is separated from parent-consumer delivery using `KosOpResult` and `eval_event_*` helpers in `eval.c` (no `KosEvent` struct)

### Core VM Structures

#### Dynamic Chain (DynNode)

The evaluator uses a unified **dynamic chain** that links all execution context:
frames, prompts, wind extents, and control regions. This replaces the previous
separate frame chain and handler chain.

**KosDynNode** -- Single tagged-union struct for all chain node kinds. Base fields
`parent`, `kind`, `flags`, `caps`, `node_id`, `skip`, **`stack`**, and **`ns`** (a 40-byte
header: `kind` and `flags` are bytes, `caps` 16 bits) precede
union `u`; an embedded **`KosInlineSegment`** (`iseg`, 8 slots) sits at the tail
of a major node.
Region kinds always own a segment -- aimed at `iseg` at construction or push and
spilled to a heap segment on growth -- so **`stack == NULL` marks a transfer
bookmark** (CC, PROMPT, GEN), which inherits the enclosing extent's segment.
The **`ns`** field is uniformly owned: an
introduced scope for `KOS_DYN_CAP_OWNS_NS` kinds (frame, ns, collect),
otherwise the live-namespace fill taken at push, so the active namespace is
always readable from the top node. Frames additionally record the displaced
frame (**`back_frame`**, borrowed) as an unwind cache. Payload variants live in
`u` (see `struct KosDynNode` in [`dynchain.h`](../koskari/lib/dynchain.h)).
**`KosDynFrame_STACK`** reads this **`stack`** field on the node, not a member
of `u.frame`.
Typedefs (KosDynFrame, KosDynPrompt, KosDynWind, KosDynNs, KosDynCC, KosDynWith,
KosDynParam, KosDynGen, …) all refer to this same struct.
**All field access must use the macros** defined in dynchain.h; do not touch union
members or base fields directly. Node kinds are enumerated by `KosDynKind`:
FRAME, PROMPT, WIND, TRY, FINALLY, LOOP, FOREACH, NS, COLLECT, CC,
PARAM, WITH, GEN (`KOS_DYN_UNKNOWN` is a sentinel). TRY, FINALLY,
LOOP, and FOREACH are the region kinds: each owns the embedded operand
segment, and each has only its own `KosDynNode_IS_*` test; there is no
shared region macro. Behavior is selected by capability bits
(`KOS_DYN_CAP_*`).

**Capabilities and the skip link.** `caps` holds capabilities and roles alike.
`kind` is the payload's discriminator and selects a node's own behaviour
(construct, clone, clear, traverse, describe). A node is found by a bit, never
by kind; a switch on kind is for a node already in hand. The caps fixed for a
kind come from one table (`kos_dyn_kind_caps`), which `kos_dynnode_init` adds
to what its caller passes.

| Bit | Name | Meaning | Kinds |
| --- | --- | --- | --- |
| 0 | `KOS_DYN_CAP_INTERCEPT` | is offered a return, a break or a continue | FINALLY |
| 1 | `KOS_DYN_CAP_LEAVES` | runs user code on a local unwind; has an obligation slot | WIND, WITH |
| 2 | `KOS_DYN_CAP_WINDS` | a transfer and a yield run its thunk out and in | WIND, dyn-with |
| 3 | `KOS_DYN_CAP_EFFECT` | holds runtime-owned state outside itself | PARAM, GEN; a TRY or FINALLY from where it takes a raise; a WIND or WITH while its after thunk or `__exit__` handles an exception |
| 4 | `KOS_DYN_CAP_BARRIER` | delimits a continuation: a prompt seek tests its tag; offered nothing | PROMPT |
| 5 | `KOS_DYN_CAP_LOOP_REGION` | break/continue target while its body runs | LOOP, FOREACH |
| 6 | `KOS_DYN_CAP_CATCH` | is offered a raise, and may take it over | TRY, FINALLY, GEN, WIND, WITH |
| 7 | `KOS_DYN_CAP_OWNS_NS` | `ns` is the node's own scope | FRAME with code, NS, COLLECT |
| 8 | `KOS_DYN_CAP_FRAME` | an activation record | FRAME |
| 9 | `KOS_DYN_CAP_GEN` | a generator span's root marker | GEN |
| 10 | `KOS_DYN_CAP_MAJOR` | owns an operand segment; selects the freelist | all but PROMPT, CC, GEN |
| 11 | `KOS_DYN_CAP_CC` | a call/cc block | CC |
| 12 | `KOS_DYN_CAP_DISCARDABLE` | a tail call may drop it with the frame's handoff | NS, LOOP, FOREACH |

`KOS_DYN_CAP_SKIP` is bits 0 to 4 and bit 6. FRAME, CC, NS, COLLECT, LOOP and FOREACH carry
no skip bit. `skip` is the nearest ancestor with a skip bit, or NULL, set by
`kos_dynnode_link`. A walk that removes nothing follows it (§5.5).

- A node may lose a skip bit at any time, so a walk tests `caps` again on every
  node reached through `skip`. A node gains one only while it is `dyn_top`.
- A segment that moves keeps its internal links. A cut, a parent set to NULL,
  leaves `skip` as it is, and nothing walks a resting segment by `skip`. The
  attach links the bottom with `kos_dynnode_link` and repairs the tail: the
  nodes from the bottom up to and including the lowest skip-bit node, which
  all name one node outside the segment.
- A resting generator span's tail names its GEN, which the state reuses, so an
  install relinks only the GEN and repairs the span
  (`kos_dyn_relink_skips`) only when the bottom's `skip` differs.
- A generator's chain moved from its own context onto a consumer's
  (`kos_dyn_gen_install_bootstrap`) is relinked whole when it has no GEN
  yet; one with a GEN links only the GEN, which the rest names already. A
  clone attached in pieces repairs the first piece's tail
  (`KosCloneShape.tail`).
- The native tests check the links (`kos_dyn_skips_hold`); the safety net does
  not.

**Context managers (`KOS_DYN_WITH`)** -- Lexical `with` and `dyn-with` share one
node kind. A dyn-with is a WITH carrying `KOS_DYN_CAP_WINDS`, not a second
`KosDynKind`: a transfer runs its exit on the way out and its enter on
re-entry. A plain `with` lacks the cap and is local: a transfer unlinks it
without running either, and a continuation's copy does not re-enter it. Policy stays in
`dynchain/dyn_with.c`; generic `dynchain.c` dispatches on kind and caps only.
See [with-dyn-with.md](interpreter/with-dyn-with.md) and `dynchain.h`.

- **Frame** (u.frame): code (owned; NULL for a code-less resume frame), pc (`KosOp *`, next instruction), acting_pc (`KosOp *`, instruction currently being executed), frame_flags (among them `KOS_FRAME_PARENT_IS_FRAME`, `KOS_FRAME_DEMAND`, `KOS_FRAME_DEMAND_INHERITED`, `KOS_FRAME_RETURN_TO_CACHE`), depth (nesting depth on the chain, §7.7), resume_kind + resume_state (a set resume receives the frame's next delivery; see §8.2), cache_slot (the consumer cache a completing step frame is stored into), fn (the function whose frame cache takes the frame back), back_frame (borrowed unwind cache). The frame's namespace is the base `ns` field.
  Macros: KosDynFrame_CODE, KosDynFrame_PC, KosDynFrame_ACTING_PC, KosDynFrame_STACK, KosDynFrame_NS, KosDynFrame_FLAGS, KosDynFrame_DEPTH, KosDynFrame_RESUME_KIND, KosDynFrame_RESUME_STATE, KosDynFrame_RESUME_NAME, KosDynFrame_CACHE_SLOT, KosDynFrame_FN, KosDynFrame_BACK_FRAME.
- **Prompt** (u.prompt): tag (owned `PyObject *`, matched by identity; NULL is the default tag, and None is never stored). No operand segment and no pc: the frame on it, the reset's body or a shift's or an abort's handler, ends it by returning. Carries `KOS_DYN_CAP_BARRIER`.
  Macro: KosDynPrompt_TAG.
- **Wind** (u.wind): code and row (the code object and the PUSH_WIND extra row whose two ASIDE fields are the before and after segments), extent (`KosExtent`: the obligation, holding the body result stored at POP_WIND or what a walk stored while the after segment runs, with the phase and the entered flag in the obligation's lent bytes; phases `KOS_EXTENT_IDLE`, `_ENTERING`, `_LEAVING`, `_LEFT`), exc (a `KosExcSlot`: the after segment runs as a handler of the obligation's exception).
  Macros: KosDynWind_CODE, KosDynWind_ROW, KosDynWind_BEFORE, KosDynWind_AFTER, KosDynWind_EXTENT, KosDynWind_OB, KosDynWind_ENTERED, KosDynWind_PHASE, KosDynWind_EXC.
- **Try** (u.try_): handler_pc, exc (`KosExcSlot`: a `KosExcState` and a state byte, `KOS_EXC_NONE`, `KOS_EXC_HANDLING` when it holds what the region's exception displaced, `KOS_EXC_FROZEN` when it holds the region's own, off the thread; the slot lends the rest of its word, where `enabled` lives). `kos_exc_slot_out` and `kos_exc_slot_in` are the only exchange code; `kos_exc_slot_displace` and `kos_exc_slot_leave` are the owner taking over as handler and giving the displaced state back. Macros: KosDynTry_HANDLER_PC, KosDynTry_ENABLED, KosDynTry_EXC.
- **Finally** (u.finally_): handler_pc, exc (a `KosExcSlot` as a TRY's, lending `enabled` and `handling_control`; handling a raise is the node's `KOS_DYN_CAP_EFFECT`, read through `KosDynFinally_HANDLING_RAISE`), handling (the raise being propagated through the body). Macros: KosDynFinally_HANDLER_PC, KosDynFinally_ENABLED, KosDynFinally_HANDLING_RAISE, KosDynFinally_HANDLING_CONTROL, KosDynFinally_EXC, KosDynFinally_HANDLING. handling_control holds a KosPendingReturnKind: the return, break or continue an unwind walk stored on the region, which POP_FINALLY re-issues once the body has run. The value itself rides the region stack.
- **Loop** (u.loop): the region record (`KosDynRegionFields`: break_pc, continue_pc, result). Its enabled state is the `KOS_DYN_CAP_LOOP_REGION` capability, which CLEAR_LOOP takes away. Macros: KosDynLoop_BREAK_PC, KosDynLoop_CONTINUE_PC, KosDynLoop_ENABLED (reads the capability), KosDynLoop_RESULT.
- **Foreach** (u.foreach): the same region record and capability (CLEAR_FOREACH takes it away), plus `req`, the `KosIterRequest` (iter, islots, send, kind) holding the loop's iterator and its in-flight step. Macros: KosDynForeach_BREAK_PC, KosDynForeach_CONTINUE_PC, KosDynForeach_ENABLED, KosDynForeach_RESULT, KosDynForeach_REQ, KosDynForeach_ITER.
- **Ns**: no payload. The scope it introduces is the base `ns` field, owned under `KOS_DYN_CAP_OWNS_NS`.
- **With** (u.with): context manager enter/exit, optional `as` name, `resume_pc`,
  extent (`KosExtent`, as a WIND's: the obligation is the exception `__exit__`
  is handling, or what a walk stored while it runs), and exc (a `KosExcSlot`,
  lending `self_bind`).
  Macros: `KosDynWith_MGR`, `KosDynWith_ENTER`, `KosDynWith_EXIT`, `KosDynWith_EXTENT`,
  `KosDynWith_OB`, `KosDynWith_PHASE`, `KosDynWith_ENTERED`, `KosDynWith_EXC`, etc.
- **CC** (u.cc): resume_pc. Macro: KosDynCC_RESUME_PC.

Nodes come in two sizes, each with a freelist in dynchain.c. A minor node
(PROMPT, CC, GEN) has no operand segment and ends before `iseg`: 56 bytes, the
header and the largest minor payload. A major node is the header, the largest
major payload (WITH, 104 bytes) and the inline segment: 232 bytes. The size
is not stored: `kos_dynnode_alloc` reads the kind's `KOS_DYN_CAP_MAJOR` from
the per-kind table, and each kind's clone and free know their own
(`kos_dynnode_clone_base_minor`, `kos_dynnode_return_minor`). KosContinuation
and KosContext have separate freelists/caches (see `dynchain.c` and
`eval/eval_context.c`).

#### KosContext -- Top-level VM Execution State

Authoritative layout is `struct KosContext` in [`eval.h`](../koskari/lib/eval.h).
It opens with the live registers -- `dyn_top`, `frame`, **`block`**
(address of the innermost operand-stack `KosSegment *`; maintained with the dyn
chain), `namespace`, `pc`, `acting_pc` (both `KosOp *`) -- then `goal`,
`pending_value`, `breaker`, `terminal`, `suspension_event` and
`flags`, followed by `token`, `domain`, `param_refs`, `param_snapshot`, the Python await
bridge (`py_resume_inject` and `py_await_iter`), `entry_call`, and
`exc_info`. A delimited
continuation's caller continues as after any call: the copy's body frame
returns to it, so no context slot holds a return pc.
Async **WITH** enter/exit suspension does **not** use separate `KosContext`
slots: state lives on the `KosDynWith` node (its `extent`: the phase and the obligation);
see `kos_dyn_return_into_top` in `dynchain.c` and `revive_await` in `eval.c`.

```c
/* Abbreviated; see eval.h for full struct KosContext */
struct KosContext {
  PyObject_HEAD
  KosDynNode *dyn_top;
  KosDynFrame *frame;
  KosSegment **block;
  PyObject *namespace;
  KosOp *pc;
  KosOp *acting_pc;
  KosXferGoal *goal;
  PyObject *pending_value;
  const volatile KosBreakerWord *breaker;
  uint8_t terminal;
  uint8_t suspension_event;
  uint32_t flags;
  KosEvaluatorToken *token;
  PyObject *domain;
  PyObject *param_refs;
  PyObject *py_resume_inject;
  PyObject *py_await_iter;
  const struct KosEntryCall *entry_call;
  KosExcState exc_info;
};
```

#### KosSegment -- Storage-Only Operand Stack

Control flow metadata (block style, labels, enabled flag) lives in the region
nodes on the dynamic chain (TRY, FINALLY, LOOP, FOREACH). `KosSegment` is purely storage:

```c
struct KosSegment {
  KosSegment **back;  /* unwind cache: enclosing owning slot, or NULL */
  size_t max;         /* allocated capacity */
  size_t len;         /* used count */
  PyObject *objs[0];  /* flexible array of values */
};
```

The `back` field is an install-time unwind cache: the owning slot that
was live when this segment's owner was installed. It serves uninstall
restoration and parent delivery. No build walks the chain behind it:
a pop whose owner's `back` is NULL takes the survivor's own segment
when it has one, and otherwise leaves a NULL block that fails fast.
Segments are single-
owner with no sharing; continuation capture deep-copies (copies are
born with `back` NULL).

#### Operand stack authority

The active operand stack for execution is **`KosContext.block`** (used
through the **`KosContext_Stack*`** helpers). That
pointer tracks the innermost **`KosDynNode.stack`** extent installed on the
dynamic chain -- not a separate “frame stack” authority.

Rules:

1. **Single source of truth** -- opcodes push/pop via **`KosContext_Stack*`** /
   **`ctx->block`**; they never touch **`KosSegment.back`** on the hot path.
2. **Universal region ownership** -- every block-structured region kind owns a
   segment (FRAME, WITH, TRY, FINALLY, LOOP, FOREACH, COLLECT, PARAM,
   NS, WIND), born in the node's embedded 8-slot `KosInlineSegment` and
   spilled to a heap segment on growth. Transfer bookmarks (CC, PROMPT,
   GEN) are transparent: the
   compiler emits their pushes mid-expression, so their extents straddle open
   operand windows on the enclosing segment.
3. **Symmetric lifecycle with unwind caches** -- installing an owning node aims
   **`ctx->block`** at its **`stack`** and stamps the segment's **`back`**
   with the displaced owning slot (frames also record **`back_frame`**);
   uninstalling restores from those caches in O(1). Transparent extents
   deliver their remaining values to the revealed segment on normal pop
   (refcount-free steal/repush) and discard them on unwind.
4. **Node-owned snapshots** -- continuation capture and transfer goals clone or
   attach nodes together with their owned **`stack`** segments. A clone made
   for an attach sets every back link inside the copy in its one pass and
   records the registers live at its top and at each split point
   (`KosCloneShape`); the first ATTACHING fills the links at the copy's
   bottom from the seam (`kos_dyn_settle_clone`), and each piece is a
   relink and a register load. Restore records are put back with no
   walk: each segment goes into the slot its node already had and takes
   the displaced segment's back link. A frozen
   GEN span is the exception: its interior caches name nodes of the same
   span and survive the freeze, and **`kos_dyn_gen_install`** rewrites only
   the bottom frame's two, which name the consumer.
5. **The cache model is authoritative** -- every build, including
   **`KOS_EVAL_SAFETYNET=1`**, trusts the caches and fails fast on a model
   violation; no chain walk stands behind them.

#### koskari_eval Return Value

`koskari_eval` returns a `KosOpResult {KosOpResultKind kind; PyObject *val}`.
Caller-facing stop kinds are `KOS_RES_RETURN`, `KOS_RES_RAISE`, `KOS_RES_YIELD`,
and `KOS_RES_AWAIT`.  `KOS_RES_RAISE` uses `PyErr` as authority (`val` is NULL).
For the others `val` carries the boundary value (new reference; caller owns it).

Internal staging of parent delivery after a callee **RETURN** does **not** add new
public kinds: `op_RETURN` tails into `kos_return_deliver`, which threads the plain
shapes and runs `eval_event_return` and `eval_parent_return_deliver`
for the rest; the caller never observes that intermediate step.

### Continuation Infrastructure

#### KosContinuation -- Captured Continuation

One record for both kinds. It holds no prompt and no reference to the
live chain: every application clones `captured_chain` (§6.4).

```c
struct KosContinuation {
  KosDynNode *captured_chain;   /* the template: kept nodes (shift) or a
                                   cloned segment (call/cc) */
  KosOp *resume_pc;             /* the instruction to resume at; NULL for
                                   a shift, whose top frame holds its own */
  uint8_t delimited;            /* 1 = shift capture, 0 = call/cc */
  PyObject *token_ref;          /* KosEvaluatorToken (ownership marker) */
  unsigned frames;              /* frames in captured_chain */
};
```

#### KosXferGoal -- Continuation Transfer State

A goal is a small record (`xfer_goal.h`, §6.1), on the heap or in the storage of its caller or its generator (`in_place`), owned by the context
(`ctx->goal`). It owns its target until ATTACHING attaches the last
piece, the split points its clone recorded, its payload, and its
continuation reference; `outer` links the
waiting enclosing goal. `kos_xfer_goal_traverse` reports those to the GC
through the context.

```c
struct KosXferGoal {
  KosXferGoal *outer;          /* waiting enclosing goal, or NULL */
  KosDynNode *target;          /* owned clone still to attach, or NULL */
  KosDynNode *seam;            /* borrowed; NULL means the root */
  uint32_t seam_id;
  KosDynNode *frontier;        /* node whose thunk we wait on, or NULL */
  uint32_t frontier_id;
  KosCloneShape shape;         /* the clone's bottom, split points, top */
  size_t piece_next;           /* the entry the next ATTACHING splits at */
  size_t piece_entered;        /* entries whose node ENTERING has run */
  KosContinuation *keep;       /* a shift's abort: LEAVING keeps the
                                  nodes it unlinks into this; borrowed */
  KosDynNode *keep_tail;       /* the last node kept */
  PyObject *payload;           /* owned: the value or the exception; a
                                  shift's abort carries the continuation */
  PyObject *continuation_ref;  /* owned, or NULL */
  KosOp *resume_pc;            /* NULL when unset */
  KosDynNode *restore;         /* owned: the copies of the template's
                                  nodes for the seam's run, or NULL */
  uint8_t phase;               /* LEAVING, ATTACHING, ENTERING,
                                  DELIVERING, WINDING_OUT, WINDING_IN */
  uint8_t is_cc_unwind;
  uint8_t voided_outer;        /* LEAVING unlinked an outer's frontier */
  uint8_t in_place;            /* storage of kos_xfer_goal_run's
                                  caller, or its generator's */

  /* a winding goal's only (§6.6) */
  KosGenState *gen_state;      /* whose list the goal works through */
  uint8_t is_throw;            /* payload is raised at the yield */
};
```

#### Dynchain source layout

`koskari/lib/dynchain.c` is the translation-unit shell. It `#include`s per-kind
units (`dynchain/dyn_*.c`), **`dynchain/dyn_walk.c`** (chain walks, pop/unwind,
transition dispatch, local raise), and **`dynchain/xfer_plan.c`**
(`kos_invoke_continuation` and `kos_chain_common_ancestor`). The
layout compiles to a single `dynchain.o`; the public C API is
**`dynchain.h`**. The goal step is its own translation unit,
**`xfer_goal.c`** / **`xfer_goal.h`**.

#### Transfer goal step (`xfer_goal.c`)

**`kos_xfer_goal_drive`** loops over the active goal and each outer it
retires into. Per phase: `goal_leave` unlinks `dyn_top` -- a node with a
skip bit through `kos_dyn_unlink_top` with `KOS_XFER_EVENT_TRANSFER`, any
other through `kos_dyn_release_top` -- until the seam is
`dyn_top` (a root GEN as seam stops there; a missing seam is a `SystemError`);
`goal_attach` links the next piece of the target -- on the seam the first
time, completing the clone from the registers there (`kos_dyn_settle_clone`)
and restoring the captured operand stacks of the live nodes from the seam
down to its frame (and that frame's registers); on the split point at
`dyn_top` after -- loads the piece's registers, installs the resume pc
once the target is used up, and frees each outer whose frontier LEAVING
unlinked (every outer when the seam is NULL);
`goal_enter` asks `kos_dyn_enter` of the split point the piece ended
at, and the goal step goes back to ATTACHING while target remains; `goal_deliver` pushes the payload,
clearing any resume the frame delivered to carries, or stages it in the
pending slot for a resume the restore put back on that frame, or
raises a cc-unwind's signal from the context's root, its
seam, as the boundary raise (`goal_deliver_signal`: every goal freed,
`ctx->terminal` set). `goal_wait` records the
frontier and marks it `KOS_DYNF_GOAL_WAIT` when a leave or enter answers
REPROLOGUE or AWAIT; LEAVING that unlinks a marked node voids the outer
goal waiting on it. `goal_wind_out` and `goal_wind_in` are the two phases
of a generator's winding goal (§6.6). `kos_xfer_goal_run` runs a goal in
its caller's storage, `kos_xfer_goal_run_kept` in its generator's, and
`kos_xfer_goal_run_pushed` runs the goal already active; all three answer
through `goal_run_answer` (§6.2, "Threading").

#### Continuation capture (`dynchain.c`)

**`kos_capture_cc`** clones the chain from the CC node's parent to the
root in one pass (`kos_dyn_capture_segment`, keeping the source ids and
reporting the clone's frame count; the clone's bottom has no parent),
checks that the clone holds a frame, then calls
**`kos_continuation_create`** and
records the frame count. A node that refuses fails the capture: a frame
whose resume kind has neither a `capture` nor a `clone` refuses by the
kind's name.

**`kos_shift_capture`** clones nothing but the prompt. It seeks the
prompt, refusing on the way a GEN, and creates the continuation over the
prompt's copy; the abort that follows keeps the nodes above the prompt
into it and counts its frames (§6.3, §6.4).

### Python-Facing Wrapper Types

**KosPyContinuation** (cont.c):
- Wraps undelimited `KosContinuation` (call/cc)
- Callable from Python: does not return; raises `KoskariContinuationApply` to perform upwards transfer via exception
- Multi-shot: clones captured state on each apply
- GC-tracked: traverses captured chain

**KosCoroutine** (coro.c):
- Wraps `KosContext` for Python coroutine protocol
- Implements `__await__`, `send`, `throw`, `close`. `__await__` returns a `KosAwaitIter` (`coro.c`), a separate iterator that holds the coroutine and forwards `send`, `throw` and `close` to it; a defer's `__await__` returns the same type. The coroutine has no iter or next slot, so it is no iterator to `next`, `for-each`, unpacking or Python's `iter`.
- State machine: NEW → RUNNING → WAITING_PY / YIELDED → DONE. WAITING_PY is a chain at rest on the coroutine's own context at a Python await; YIELDED, a chain at rest at a yield. Either belongs to whoever stepped it, and its own Python protocol drives it. RUNNING with `in_send` set is active, on its own context under a Python drive, and every send, throw and close is refused while it lasts, with ValueError "coroutine already executing", as CPython refuses a running coroutine; `in_send` stays set through a forward into the inner awaitable, where the state reads WAITING_PY. A coroutine whose program moved to an awaiter, taken fresh, is DONE from that moment.
- Created by an Expression (`KosCoroutine_NewFromCode`) or by a Function call from Python (`KosCoroutine_NewFromFrame` over the function's ready frame); the record holds the frame until the first send wraps it in a context, or a Koskari await takes it (`KosCoroutine_TakeFresh`, swapped into the await frame); send and throw call `koskari_eval()`. (Continuation invocation from Python raises; it does not create a KosCoroutine.)
- A Koskari await of a coroutine already started (WAITING_PY, YIELDED, RUNNING or DONE) goes to its Python protocol, which refuses it: "coroutine is being awaited already" for a suspended one, as CPython refuses a second awaiter with `cr_await` set, ValueError "coroutine already executing" for a running one (its `__await__` returns its iterator, and the step that follows refuses it, as CPython's send refuses a running coroutine), "cannot reuse already awaited coroutine" for a finished one. The refused coroutine stays on its own context, with whoever started it. The Python-side `__await__` refuses a suspended one the same way, unless `in_send` is set: a coroutine forwarding into its awaitable is running, not suspended.

**KosPyAsyncGen** (iter.c):
- Wraps `KosContext` for async generator protocol
- `__aiter__` returns self
- `__anext__` returns a stepper awaitable (`KosIterAdapt_Anext`, `iterate.c`)
- When stepped from **within** a Koskari eval (e.g. `await-for-each`), the gen’s frame is **attached** to the current context and stepped in the same loop; when stepped from Python (`__anext__`), the stepper enters `koskari_eval` on the adapter's context (see **Eval Entry** for the full `koskari_eval` signature). A stepper awaited from Koskari is taken on an await frame: not yet started, its step is a next or throw request on that frame with the step kind as the resume; already started (its step running, or suspended mid-await under a Python drive), it is refused with the reuse error CPython gives a second await of its method, "cannot reuse already awaited __anext__()/asend()" or "cannot reuse already awaited aclose()/athrow()", and its step stays with whoever started it.

#### Synchronous entry points (demand / tp_iter)

For **synchronous** Python code (e.g. tests, scripts) that does not use `asyncio`:

- **KosCoroutine.demand()**: Marks the coroutine's frames `KOS_FRAME_DEMAND_INHERITED` and runs it to completion on the demand path (no asyncio). A wait it makes is refused in-eval (`eval_event_await`). If it was already suspended on a Python awaitable, `demand()` resumes that first, and if it waits still, throws a `KoskariSyncViolation`, "async suspension is not allowed in demand", into it (`coroutine_demand_refuse`, through `kos_demand_refuse_await`). A value the awaitable returns completes the await and the coroutine runs on; a later, different await that suspends gets its own throw. An error the awaitable raises, the violation included, is raised at the await in the body, where a `try` may catch it; uncaught, cleanup runs, the object is done and `demand()` raises it. An awaitable that suspends again is refused again, a fresh violation thrown at every suspension until it returns or raises; nothing closes it. The demand core's own refusals follow the same rule, through the helper `eval_event_await` uses (`kos_demand_refuse_await`): a Python callable under demand is called under a demand entry on the thread's stack (`kos_tls_enter_demand`), a Python awaitable it or a Koskari root returned is stepped under another (`demand_settle_python`), and a Koskari one is settled on a demand root of its own (`demand_settle`). A context entered from one in demand is in demand for that run: `kos_tls_take_demand` (`domain.c`) sets `KOS_CTX_DEMAND` from the active context's running frame each time a context goes onto the thread's stack, unless an event loop started since the active one did, which the thread's async generator hook tells (`KosTlsEntry.loop_hook`). `kos_eval_in_demand` reads the flag or the frame's marks.
- **`iter(agen)` / `for x in agen`** / **`agen.demand()`**: `tp_iter` returns a **KosPyIter** (`KosIterAdapt_PyIter`), the CPython iterator over the provider; the AsyncGenerator's `demand` method (`asyncgen_demand`, `iter.c`) returns the same, under the name the coroutine's method has. A step from Python applies demand; Koskari iteration through a KosPyIter flattens, since its KosIter suite forwards to the provider. Demand around a generator function evaluates none of its body at the call: the wrapper readies the function's frame and makes the sync generator over it (`KosPyGenType`, `KosGen_NewFromFrame`). That type has the `AsyncGenerator`'s layout and KosIter suite and a python generator's protocol (`__iter__` returning itself, `__next__`, `send`, `throw`, `close`, stepped from Python through `KosIterAdapt_Next` on the generator's own context with no KosPyIter over it), with `KosGenState.demand` set so every install of its frame takes `KOS_FRAME_DEMAND_INHERITED` whoever steps it. A generator-function `__iter__`, a Demand as every `__iter__` is, gives that to Python's `iter(obj)` and to a Koskari acquire alike.
- **`demand-iter`**: the value form converts an iterator (`KosDemand_ConvertIterator`, `demand.c`): a sync generator, a demand iterator and a plain sync iterator pass as they are; any other KosIter provider and anything with `__anext__` is wrapped in the demand iterator (`KosDemandIteratorType`, `transform/demand_iter.c`), a provider that is its own CPython iterator and installs each step, send, throw and close as a request on its source under a frame marked `KOS_FRAME_DEMAND`. `decorate: True` makes a callable instead: the plain Demand for a generator function, else a Demand subtype whose install is `KosContext_CallInto` with a resume that converts the return. The `decorate-subject` syntax has a `demand-iter` arm that passes the flag.

Use **`asyncio.run(expr())`** or **`await expr()`** when you need the full asyncio stack.

### In-loop flattening (same koskari_eval run)

To avoid recursive C calls and keep a single state machine:

1. **CALL (Koskari callables)**: The CALL opcode's class dispatch (`kos_call_invoke_impl`) installs an exact `KosFunction` directly (`KosFunction_InstallCall`) and routes every other KosCallable through `kos_call_push`, which resolves the call suite and dispatches the install slot; the slot installs its own frame (TAIL_CALL reuses the current one). The evaluator does **not** call Python or recurse into `koskari_eval`; it continues the dispatch loop. The install slot is `kc_vinstall` in the call suite (`evaluated.h`, `callable.h`).

2. **RETURN (frame has parent, normal call return)**: When the callee's parent is a plain bytecode frame, a discardable extent over one, or a frame waiting on a resume, `kos_return_deliver` frees the callee, delivers (push onto the parent's stack, or hand the value to the resume), and threads on (§2.6). Otherwise `kos_return_deliver` runs **`eval_event_return`**, which runs the unwind walk if extents sit above the frame, pops it, and delivers through the consumer frame's resume or **`eval_parent_return_deliver`** (a RESUME answer for a resume-carrying parent at dyn_top, the pending slot for one under a WIND or WITH node, or the parent stack, then **`kos_dyn_return_into_top`** for WIND/WITH). The outer `koskari_eval` caller still does not observe a completion event for this path unless the evaluator eventually stops for another reason.

3. **NEXT/ITER_NEXT (KosIter providers)**: the NEXT opcodes (**`OBJECT_NEXT`**, **`VAR_NEXT`**, **`FAST_NEXT`**, through **`KosContext_NextResumeRequest`** and **`KosContext_NextResumeSite`**) step the provider with a next resume set on the frame, owning the iterator as its state; **`ITER_NEXT`** and its fused twins step the innermost **`KOS_DYN_FOREACH`** region's iterator through **`KOS_ITER_STEP`** (the fetch `kos_iter_fetch` by the request's kind) with the step resume set; both with the live **`KosContext *ctx`** from the opcode. A generator provider's `ki_step` attaches its frozen chain via **`kos_dyn_gen_install(ctx, owner, state)`** so **`kos_dyn_resync_chain`** updates the same **`ctx`** the dispatch loop uses. The installed frames run until YIELD or RETURN, delivered to the consumer frame's resume via **`iter_deliver_to_resume`**, and the loop continues with the consumer as `frame`. No recursive `koskari_eval(agen->ctx, ...)`.

4. **YIELD (top-level)**: A root GEN's YIELD tails into `kos_yield_deliver`, whose **`eval_event_yield`** freezes the GEN (`kos_dyn_yield_gen`, `kos_dyn_gen_freeze`), tags suspension for the caller, and marks the result terminal. A flattened GEN's YIELD takes the same function: it freezes and answers `EVAL_RESUME`, and `kos_eval_resume_live` enters the consumer frame's resume (§9.6).

5. **RETURN/YIELD (root)**: A RETURN from a root frame or from a frame whose GEN parent is the context root, and a YIELD with no consumer resume, end the eval: `koskari_eval` returns `KOS_RES_RETURN` or `KOS_RES_YIELD`.

6. **Freeze (dynchain)**: `kos_dyn_gen_freeze(ctx, gen)` detaches the span from `dyn_top` down to the generator's root frame, with the GEN, into the generator object's state, or answers 1 with nothing changed for a span holding a dyn-wind or a dyn-with, which the yield winds out and rests through `kos_dyn_gen_freeze_wound` (§6.6); `kos_dyn_gen_install(ctx, owner, state)` attaches it again for the next step.

### Pushing results and auto-await

The evaluator **auto-awaits** in these places:

1. **CALL (Python path)**: When the callable is a Python object and the call returns a coroutine/awaitable, the VM awaits it (eager step or suspend/resume) and pushes the final value; otherwise the call result is pushed as-is.
2. **AWAIT opcode**: The value on TOS is explicitly awaited; the VM suspends or injects the result.
3. **Async iteration**: The step, send, throw and close of an async iterator are awaited, by the instructions that make them and by the collector (§2.4.1).
4. **WITH**: What `__enter__` or `__exit__` returns is settled on the node before the body or the exit goes on.

All other opcodes push their result with **no** automatic await. That includes: CONST, VAR, GLOBALS, LOCALS, FAST, getattr, subscript, binary ops, yield-from yielded or final value, and any value that was already awaited or is not an awaitable. An element is never awaited, only the step that gave it. This avoids re-awaiting delegate results from YIELD_FROM and keeps semantics predictable.

At each of these sites an awaitable whose type carries the await suite (`kos_await`, `evaluated.h`) is not eager-stepped: the settle pushes an await frame above the awaiter, uncounted against the frame limit, with the suite's kind as its resume, and stages the awaitable for the prologue's delivery; the AWAIT opcode pushes the frame and hops into the kind directly. The kind continues the awaitable's chain under that frame (`coro.c`, `defer.c`, `iterate.c`), or hands an awaitable it cannot take to `kos_await_python`, the eager step as a thread function on the same frame, whose suspension sets a pass-through resume so the revive's delivery returns from the frame. A type whose suite marks it plain at implicit sites (a Defer) is a value there, and `KosEval_ResultIsValue` reads that flag.

#### AWAIT resume and pending WITH exit

When `koskari_eval` returns `KOS_RES_AWAIT`, the caller (e.g. KosCoroutine.send or
the sync adapter) sends the await result and calls `koskari_eval` again. On
re-entry, **revive** runs before the next opcode is dispatched. **`revive_await`**
(in `eval.c`) pushes the await result (from `py_resume_inject` or the send value)
onto the current block, then calls **`kos_dyn_return_into_top`**. An awaitable
protocol call installs no frame and the pending phase is set only on
dyn_top, so the check is a dyn_top test: a WIND or WITH in a pending phase
is returned into (`kos_dyn_return_into` takes the value off the block and
finishes the enter or the leave: a with's `__enter__` result binds the `as` name, its
`__exit__` result that swallowed a raise leaves a SWALLOWED obligation), and when what finished was a leave the
node is unlinked through `kos_dyn_unlink_top_take`, the unlink behind `kos_dyn_unlink_top` with a slot for a stored return, which delivers the body value
or `None` on swallow, re-raises a stored exception, or hands a stored return
back for `KosEval_ResumeReturn`. The `__aexit__` return is never left on the
block for RETURN to use. A goal waiting on that node is not unlinked here; the
goal step does it. See [with-dyn-with.md](interpreter/with-dyn-with.md) for the full async exit flow.

### Public C API

#### DynNode Chain Management

Chain operations dispatch on `KosDynKind` and `KOS_DYN_CAP_*` across
`dynchain.c` and the included `dynchain/dyn_*.c` units (switch-based helpers
per kind). Walk/pop/transition helpers live in **`dynchain/dyn_walk.c`**.

**Context:** Mutators and chain-aware helpers exposed from `dynchain.h` take
**`KosContext *ctx`** as their first parameter. After edits to
**`dyn_top`** / **`frame`** / operand stack ownership that do not
go through push or commit, call **`kos_dyn_resync_chain(ctx)`**
so the live registers match the chain (it also restamps the attached
prefix's unwind caches).

Representative signatures (see **`koskari/lib/dynchain.h`** for the full set):

```c
/* Generic push/pop */
void kos_dyn_push(KosContext *ctx, KosDynNode *node);
KosOpResult kos_dyn_unlink_top(KosContext *ctx, KosXferEvent event);

/* Push/pop frames */
KosDynFrame *kos_dyn_push_frame(KosContext *ctx, KosCode *code, PyObject *ns);
int kos_dyn_pop_frame(KosContext *ctx);

/* Generator span: detach at a yield, attach for a step. The freeze
   answers 1, with nothing changed, for a span that must wind out */
int kos_dyn_gen_freeze(KosContext *ctx, KosDynGen *gen);
int kos_dyn_gen_freeze_wound(KosContext *ctx, KosDynGen *gen);
int kos_dyn_gen_install(KosContext *ctx, PyObject *owner, KosGenState *state);

/* Push/pop prompts (RESET; the return of the frame on the prompt);
   tag is NULL for the default tag */
KosDynPrompt *kos_dyn_push_prompt(KosContext *ctx, PyObject *tag);
int kos_dyn_pop_prompt(KosContext *ctx, KosDynPrompt *prompt);

/* Wind, regions, NS, COLLECT, CC, … -- all first-arg ctx */

/* Nearest enabled LOOP or FOREACH (for break/continue) */
KosDynNode *kos_dyn_find_loop(KosContext *ctx);

/* The GEN a yield in the running frame suspends; raises with no GEN */
KosDynGen *kos_dyn_yield_gen(KosContext *ctx);

/* Enter, leave and return into: each a switch on the node kind to the
   kind's own function (dyn_wind.c, dyn_with.c and the others) */
KosOpResult kos_dyn_enter(KosContext *ctx, KosDynNode *node);
KosOpResult kos_dyn_leave(KosContext *ctx, KosDynNode *node,
                          KosXferEvent ev);
int kos_dyn_return_into(KosContext *ctx, KosDynNode *node,
                        KosXferEvent ev);
void kos_dyn_wound_out(KosDynNode *node);

/* The one unlink site, and the return of a thunk / __exit__ into dyn_top */
KosOpResult kos_dyn_unlink_top(KosContext *ctx, KosXferEvent ev);
KosOpResult kos_dyn_return_into_top(
    KosContext *ctx,
    KosObligation *stored_return);

/* Obligations on WIND / WITH */
KosObligation *kos_dyn_node_ob(KosDynNode *node);
int kos_dyn_ob_store_value(KosDynNode *node, PyObject *val);
int kos_dyn_ob_store_exception(KosDynNode *node, PyObject *typ, PyObject *val, PyObject *tb);
int kos_dyn_ob_store_return(KosDynNode *node, PyObject *val, uint8_t path);

/* Unwind to a specific chain position under a raise, for a transform's
   step that is abandoned */
KosOpResult kos_dyn_unwind_to_node(KosContext *ctx, const KosDynNode *target);
```

#### Continuation Capture and Invocation

```c
/* Begin a shift's capture: one walk from dyn_top locates the nearest
   prompt carrying tag, refusing at a GEN and at a node that cannot be
   captured; the continuation starts as
   the prompt's copy */
int kos_shift_capture(KosContext *ctx, PyObject *tag,
                      KosContinuation **out_k, KosDynPrompt **out_prompt);

/* The prompt an abort goes to */
KosDynPrompt *kos_abort_prompt(KosContext *ctx, PyObject *tag);

/* Leave everything up to prompt and run aside above it over ns, with
   payload on its stack; with keep, the nodes left become that
   continuation's template */
KosOpResult kos_abort_to_prompt(KosContext *ctx, KosDynPrompt *prompt,
                                KosCode *aside, PyObject *ns, int owns_ns,
                                PyObject *payload, KosContinuation *keep);

/* Unlink dyn_top and hand it to the caller: a shift's abort keeping
   the nodes it leaves */
KosOpResult kos_dyn_unlink_top_keep(KosContext *ctx, KosDynNode **out_kept);

/* A node with no skip bit leaving under an event, and freed */
void kos_dyn_release_top(KosContext *ctx, KosDynNode *node, KosXferEvent ev);

/* Capture continuation (call/cc) */
int kos_capture_cc(KosContext *ctx, KosContinuation **out_k);

/* Call a continuation from a call site: a delimited one runs its goal in
   place, an undelimited one is pushed as below */
KosOpResult kos_call_continuation(KosContext *ctx,
        KosContinuation *k, PyObject *value,
        PyObject *continuation_ref);

/* Call a continuation by pushing a goal (continuation_ref keeps the
   wrapper alive until the goal is freed) */
int kos_invoke_continuation(KosContext *ctx,
        KosContinuation *k, PyObject *value,
        PyObject *continuation_ref);

void kos_continuation_free(KosContinuation *k);
```

#### Transfer Goals

```c
/* Allocate a goal: target is an owned chain (or NULL), seam is borrowed and
   on the live chain (or NULL for the root); references are taken to payload
   and continuation_ref. NULL with PyErr set on failure (target freed). */
KosXferGoal *kos_xfer_goal_new(KosDynNode *target, KosDynNode *seam,
        PyObject *payload, KosOp *resume_pc,
        PyObject *continuation_ref, int is_cc_unwind);

void kos_xfer_goal_free(KosXferGoal *goal);

/* Make goal active; the current one becomes its outer and waits */
void kos_xfer_goal_push(KosContext *ctx, KosXferGoal *goal);

/* Free the active goal and every outer; the chain is left as it is */
void kos_xfer_goal_abandon_all(KosContext *ctx);

/* Proceed as far as the chain allows: NORMAL (none left, or waiting),
   REPROLOGUE (a frame was installed), AWAIT, YIELD (a generator's yield
   has left its last winder), RAISE (with ctx->terminal set for a foreign
   cc-unwind's boundary raise) */
KosOpResult kos_xfer_goal_drive(KosContext *ctx);

int kos_xfer_goal_waits_on(KosContext *ctx, const KosDynNode *node);

/* Whether the active goal would act now: it waits on no node, or on
   dyn_top */
int kos_xfer_goal_will_drive(KosContext *ctx);

/* Run a goal in its caller's storage, in its generator's, or the one
   already active; NORMAL when the frame left live can be threaded into */
KosOpResult kos_xfer_goal_run(KosContext *ctx, KosXferGoal *goal);
KosOpResult kos_xfer_goal_run_kept(KosContext *ctx, KosXferGoal *goal);
KosOpResult kos_xfer_goal_run_pushed(KosContext *ctx);
```

#### Context and Frame Lifecycle

```c
/* A Python object (koskari.lib.Context): new reference; the last
   holder's Py_DECREF deallocates it */
KosContext *KosContext_New(KosDynFrame *top, KosTlsState *s);

/* Frame constructor */
KosDynFrame *kos_dynframe_new(KosDynNode *parent, KosCode *code,
        PyObject *ns);
```

#### Call Operations

Koskari-to-Koskari calls (CALL/TAIL_CALL opcodes) enter `kos_call_invoke` (§7.6), which preps the frame (push for CALL, reset for TAIL_CALL) directly for a KosFunction and dispatches any other callable's install slot through `kos_call_push`, and execution continues in the same eval. The install slot is `kc_vinstall` (`evaluated.h`).

#### Eval Entry

```c
KosOpResult koskari_eval(KosContext *ctx, KosTlsState *s,
                         PyObject *send_val, PyObject *throw_typ,
                         PyObject *throw_exc);
```

Main entry point: runs opcodes until boundary (RETURN/RAISE/YIELD/AWAIT).
Returns a `KosOpResult`: kind is `KOS_RES_RETURN`, `KOS_RES_RAISE`,
`KOS_RES_YIELD`, or `KOS_RES_AWAIT` on a normal boundary; `KOS_RES_FATAL` on
a hard internal fault (PyErr also set).

`s` is the calling thread's record, or NULL to resolve it at entry.
`send_val`, `throw_typ`, and `throw_exc` are the resume arguments (all may be
NULL for a fresh start or a NULL resume after YIELD). On re-entry after
suspension the appropriate `revive_*` helper is selected via
`KosContext_SUSPENSION_EVENT`.

##### Internal Phase Structure

`koskari_eval` runs entry/revive normalization and the transfer goal
drain, then calls `kos_eval_prologue` and leaves through
`koskari_eval_cleanup` with the boundary result the chain hands back
(§1.2); a raw, unmarked result is applied through `apply_kos_op_result`
and the prologue called again.

| Section | Helper | Responsibility |
|---------|--------|----------------|
| 0 | `eval_phase_entry_call` | A boundary entry's call recorded on the context (`entry_call`): installed as the root frame, or called from a code-less root frame carrying its resume |
| 1 | `eval_phase_entry` | Entry/revive normalization; `process_raise` for the EXCEPTION outcome |
| 2 | `eval_phase_transfer` | Transfer goal drain; terminal RETURN(None) when no frame and no hook remain |
| prologue | `kos_eval_prologue` (thread function) | Poll when the breaker is up; staged delivery to its resume; `PyErr_Occurred()` → **`process_raise`**; goal step; resume delivery; loops until none asks to run again (§8.2); then fetch the `KosOp` at `ctx->pc` (`KOS_EVAL_PREPARE_NEXT_INSN`) and tail-call its `fn` |
| poll | `kos_eval_poll` (thread function), `kos_eval_poll_now` | GIL yield when requested, then `Py_MakePendingCalls`; reached by tail call from a cooperation point that found the eval breaker up (§1.6), and called in place by the prologue's passes |
| events | `kos_eval_raise`, `kos_return_deliver`, `kos_yield_deliver`, `kos_eval_await`, `kos_eval_control_returned` (thread functions) | Each runs its event helper (`process_raise`, `eval_event_return`, `eval_event_yield`, `eval_event_await`, `kos_eval_post_opcode_control_returned_after_hook`). The return and control-returned functions thread on for `DISPATCH`; the raise, return and yield functions tail into `kos_eval_resume_live` for `RESUME`; all tail into the prologue for `REPROLOGUE` and return a boundary otherwise |
| fallback | `apply_kos_op_result` | In `koskari_eval` only, for a raw result a producer returned instead of tailing: the same routing to the event helpers |

Phase helpers answer with `KosOpResult` directly -- there is no separate
`KosEvalStep` intermediary.

##### Opcode results

Opcode handlers end in a `RESULT_*` macro (§2.5); the continuing forms
tail-call the next handler, the event forms tail-call the event's thread
function, and a helper's answer is a **`KosOpResult {KosOpResultKind
kind; PyObject *val}`** built with the `EVAL_*` macros defined in
`eval.h`, which the handler's `RESULT_RELAY` routes:

| Macro | Kind | Meaning |
|-------|------|---------|
| `EVAL_NORMAL()` | `KOS_RES_NORMAL` | Next instruction is at `ctx->pc`; thread |
| `EVAL_POLL()` | `KOS_RES_POLL` | As NORMAL from a frame install with the breaker up; tail into `kos_eval_poll` |
| `EVAL_REPROLOGUE()` | `KOS_RES_REPROLOGUE` | Tail into the prologue before the next instruction |
| `EVAL_RAISE()` | `KOS_RES_RAISE` | PyErr set; tail into `kos_eval_raise` (**`process_raise`**) |
| `EVAL_YIELD(v)` | `KOS_RES_YIELD` | Generator yield; tail into `kos_yield_deliver` (**`eval_event_yield`**) |
| `EVAL_AWAIT(v)` | `KOS_RES_AWAIT` | Suspend on awaitable; tail into `kos_eval_await` (**`eval_event_await`**) |
| `EVAL_RETURN(v)` | `KOS_RES_RETURN` | Frame return; tail into `kos_return_deliver` (plain arms, else **`eval_event_return`**) |
| `EVAL_DISPATCH()` | `KOS_RES_DISPATCH` | Live registers retargeted; thread |
| `EVAL_RESUME(v)` | `KOS_RES_RESUME` | The live frame's resume takes `v`; tail into `kos_eval_resume_live` |
| `EVAL_CONTROL_RETURNED()` | `KOS_RES_CONTROL_RETURNED` | Plain-Python tail call completion; tail into `kos_eval_control_returned` |
| `EVAL_FATAL()` | `KOS_RES_FATAL` | Non-PyErr internal fault; `koskari_eval` returns `KOS_RES_FATAL` immediately |

**`process_raise`** is the common entry for all exception dispatch (the
unified RAISE ingress; see §4.1): called from
`kos_eval_raise` (opcode errors), `kos_eval_prologue`
(pending at the prologue), `kos_eval_post_opcode_control_returned_after_hook`
(hook error path), `eval_event_await` (demand denial),
`apply_kos_op_result`, `eval_phase_entry` (revive throw), and transfer
goal step failures.

**CONTROL_RETURNED path:** `kos_eval_post_opcode_control_returned_after_hook`
runs `kos_dyn_return_into_top` when a WIND or WITH is current, hands a
RAISE to `process_raise`, and otherwise ends in `kos_eval_delivery_done`
(DISPATCH or REPROLOGUE). All paths use `KosOpResult` directly.

##### Exception ownership note

When `kos_dyn_unwind_raise` returns `EVAL_RAISE()` (no handler
found), it has injected traceback and left `PyErr` set. The
`KOS_RES_RAISE` result signals the unhandled raise to the caller;
`PyErr` is authoritative.

#### GC Helpers

```c
int kos_dynnode_traverse(KosDynNode *node, visitproc visit, void *arg);
int kos_dynchain_traverse(KosDynNode *node, const KosDynNode *stop,
        visitproc visit, void *arg);
int kos_continuation_traverse(KosContinuation *k, visitproc visit, void *arg);
int KosStack_Traverse(KosSegment *block, visitproc visit, void *arg);
int kos_xfer_goal_traverse(KosXferGoal *goal, visitproc visit, void *arg);
```

The context's own traverse is the static `context_traverse` in
`eval/eval_context.c`.

### Ownership and Invariants

1. **Context ownership**: A `KosContext` is a Python object; every holder
   (coroutine, async generator, map, filter, iteration adapter) keeps its
   own reference and the last one deallocates it. `koskari_eval` holds one
   for the length of an eval.

2. **Chain ownership**: The dynamic chain is owned by the context. On
   continuation capture, chains are cloned for multi-shot semantics.

3. **Suspension**: When `koskari_eval` returns `KOS_RES_AWAIT`, the context's
   `py_await_iter` holds the iterator. Resumption injects result onto stack.

4. **Multi-shot**: Every call of a continuation clones its captured chain,
   so calls are independent. A delimited continuation's clones are new
   extent instances (node id 0); an undelimited continuation's clones keep
   the captured node ids, which the common-ancestor match reads.

5. **GC safety**: Only Python-visible wrapper objects are GC-tracked.
   Internal C structs are traversed via wrapper `tp_traverse`.

6. **Python boundary**: The chain is per-context. Delimited capture only finds
   prompts in the current chain, by tag identity. A delimited continuation's
   call from Python is blocked
   in `DelimitedContinuation`'s `kc_pycall` worker
   (`delimited_continuation_call`, always raises).

7. **Hook isolation**: Wind/unwind hooks execute with isolated operand stacks
   and cannot observe or modify the enclosing frame's stack.

### Wind/Unwind Ordering

On continuation transfer from the current chain to a target segment:

A transfer runs the thunk of a node carrying `KOS_DYN_CAP_WINDS` (WIND,
dyn-with) and swaps the cells of a PARAM (`KOS_DYN_CAP_EFFECT`); the
walks test caps, never the kind. A plain `with`,
`try` and `finally` are local and run nothing of their own under a
transfer.

1. **LEAVING**: unlink from `dyn_top` down to the seam, innermost first.
   Each WIND with `entered = 1` runs its `after` thunk; each dyn-with runs
   `__exit__`; PARAM extents restore.
2. **ATTACHING** and **ENTERING** alternate, outermost extent first:
   ATTACHING links the target up to and including the next split point,
   and ENTERING runs that node's enter with only the extents outside it on
   the chain. Each WIND runs its `before` thunk and is marked
   `entered = 1` when it returns; PARAM extents re-bind; a dyn-with runs
   `__enter__`.

The seam per transfer:

- **Abort, and a shift's abort**: the prompt. Every extent between the
  abort or shift and its prompt leaves before the handler runs.
- **Call of a delimited continuation**: the caller's `dyn_top`.
  Nothing leaves; the captured extents enter, each as a new instance, and
  leave again when the copy's body returns or raises through them.
- **Call of an undelimited continuation**: the lowest common ancestor, so
  a wind, parameterize, or dyn-with that encloses both the capture point and
  the call point neither leaves nor re-enters. ATTACHING restores the
  captured operands of the shared nodes down to the ancestor's frame.

A `dyn-wind` inside a reset whose body shifts and whose handler
calls `k` twice runs: before, after (the abort), before, after (first
call), before, after (second call).

A yield and the step that resumes it run the same nodes in the same
order, over the generator's span and without unlinking: the yield
leaves innermost first, the step enters outermost first (§6.6).

---

## 12. Related Documentation

- [design/interpreter/stencil-compilation.md](interpreter/stencil-compilation.md) -- Copy-and-patch native lowering built on the threaded handler form (proposal)
- [design/TODO.md](TODO.md) -- open work including async nested await during transfer
- [design/interpreter/execution-invariants.md](interpreter/execution-invariants.md) -- Execution model invariants
- [design/interpreter/bytecode.md](interpreter/bytecode.md) -- Bytecode format and opcodes
- [design/language/control-flow.md](language/control-flow.md) -- Language-level control flow including reset/shift
