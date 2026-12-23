# Koskari jargon -- reference

The project's admitted jargon: terms that stand in for longer
explanations. Every entry can be unwrapped back to its definition, and
the definition applies consistently across the whole project.

The admission rule: words exist to communicate, and improperly used
jargon is an anti-word. A term earns a place here only when it is
specific, its definition is immediate or consistently applicable
project-wide, and that definition is discoverable (here). Never pick a
new name for something that already has a name -- an iterator is an
iterator. A metaphorical term used in one context needs a lead-in
defining it there, or an entry here. When reporting or documenting,
prefer unwrapping: say what actually happened rather than the label
that compresses it.

Terms are alphabetical. Code identifiers (function, type, enum names)
are not jargon and are not listed; they are looked up in the source.


## ambient async

Koskari execution is asynchronous without syntax: any expression may
suspend on an awaitable, and awaitable results reaching implicit sites
(a call's result, an explicit AWAIT) are automatically awaited
in place. A koskari function called from koskari code produces no
coroutine object; any part of the callee may await, invisibly to the
caller. Futures and Tasks are exempt at implicit sites (they are
handles by convention; only explicit await drives them), as are Defer
objects. Contrast: the demand path.

## aside

A Code that an instruction runs directly on the chain, in a frame of
its own that takes no arguments, with no Function or Expression layer
around it. The word names the invocation: the Code is an ordinary Code
in the constant pool of the code it is written in, and records nothing
about being an aside. The instruction that carries it (`RESET`,
`ABORT`, `SHIFT`, `PUSH_WIND`) runs it, and its frame leaves by its
`RETURN` like a callee. A reset's body, a shift's or an abort's
handler, and a dyn-wind's before and after segments are asides.

What a lambda would give the same code is a closure built on every
pass and a call through the general call path; an aside gives a frame
at the moment it is needed and nothing before.

An aside runs over one of two namespaces, chosen by the kind of the
field that carries it. In an `ASIDE_NS` field it gets a namespace built
from its own spec when it is run, whose closure names come from the
namespace live at the instruction that runs it (a shift's handler,
whose one local is the continuation's name). In an `ASIDE` field it
runs over that live namespace itself (a reset's body, an abort's
handler), so its spec is that scope's and its names are the enclosing
function's. A dyn-wind's segments are in `ASIDE` fields and run over
the namespace live at the `PUSH_WIND`, which the wind node records,
since a transfer can fire them long after that instruction.
Reference: OPCODES.md, EVALUATOR.md §6.

## await frame

The native frame an await of a Koskari awaitable runs on: pushed above
the awaiter, uncounted against the frame limit, with the awaitable's
await kind (its type's await suite) as the resume. The kind continues
the awaitable's chain under it, a fresh coroutine's frame swapped in
or a step requested on it, and the
frame's return delivers the awaited value where the awaiter's push would
have. Reference: FLATTENING.md.

## boundary

The seam where the python calling convention and the evaluator loop
cross into each other -- in either direction -- where the behavior of
the system being designed can no longer reach. Python calling into
koskari crosses a boundary (tp_call, `__anext__`, the adapters);
koskari calling out to a plain python callable crosses one the other
way. Reserve the word for that seam. (The dynchain's for-each region was
once called a "boundary node"; the code names the node kind.)

## bootstrap

The core builtins written in Koskari itself (`koskari/bootstrap/*.ki`),
compiled and loaded at package import time. "A bootstrap chain" on a
generator is the not-yet-run frame set created at generator
construction, before its first step.

## breaker trip

A cooperation point finding CPython's eval breaker up and diverting to
the trampoline instead of threading on. The eval breaker is the word
CPython's own loop tests for a GIL request or a pending signal; the
evaluator reads the same word through the compat headers and tests it
at four points, the places that close a cycle: `CONTINUE`, a frame
install in the call core, a resume hop, and the prologue re-entry. On
a trip `CONTINUE` returns `EVAL_NORMAL`, the call core returns
`EVAL_REPROLOGUE`, and a resume hop stages through `DISPATCH`; each
arrives at the trampoline's poll, which yields the GIL if requested,
runs `Py_MakePendingCalls`, and re-enters where the point left off.
With the breaker down the point threads straight on. Reference:
EVALUATOR.md §1.6.

## chain (dynchain, dyn node)

The unified parent-linked list of dynamic-extent nodes -- frames,
try/finally regions, with and wind extents, loop and foreach regions,
prompts, generator nodes -- that replaces separate frame and
handler stacks. "On the chain" means installed in the running
context's dynamic extent. Reference: EVALUATOR.md §5, `dynchain.h`.

## codex

The serialization format for compiled `Code` objects (`.kio` files),
written and read by `koskari/serialize/`.

## defer

A single-shot suspended computation object (`KosDefer`): created
without running, driven to completion once when demanded or awaited.
Defers are exempt from ambient auto-await at implicit sites. Reference:
api docs for the defer type.

## demand path (demand, demand-sync)

Synchronous, run-to-completion driving of koskari code: the caller
requires a value now and genuine suspension is an error
(KoskariSyncViolation). A demand call is a dynamic extent with no
dynchain node of its own: two frame flags cache it, `KOS_FRAME_DEMAND`
on the frame that owns the extent and `KOS_FRAME_DEMAND_INHERITED` on
a frame under an extent introduced elsewhere. The denial is
centralized where the evaluator would suspend. An awaitable that
completes without suspending passes. "Demand surface" types (Demand,
KosPyIter from Python) present this driving to python callers. Contrast:
ambient async.

## dud

A node, or a frame's resume, that a continuation cannot be applied
across. A capture copies it all the same, and the copy is the dud: the
transfer that comes to set it up raises, naming what it is. A
continuation used where its transfer never reaches the dud succeeds.
The duds today are a WIND or WITH captured while a transfer or a
generator's winding was running its before, after, `__enter__` or
`__exit__` (`KOS_DYNF_DUD`), and a frame waiting in one of the four
await resume kinds. Reference:
interpreter/dynnode-reunification.md.

## durable context

A provider's own `KosContext` that persists across its steps, reported
through the iter suite's `ki_pyctx` slot -- the generator keeps one, so
its suspended frames and context-level state (parameterize extents, an
in-flight await iterator) survive between steps. A durable context the
suite marks recyclable (`ki_pyctx_recyclable`: KosMap, KosFilter)
holds no state between completed steps -- the adapters reset it at
their completion points and drive it with fresh-step semantics; it
exists to avoid a context allocation per element. A provider without
a durable context is driven against an adapter-owned host context
instead.

## eager step

Advancing a freshly obtained awaitable by one `send(None)` immediately,
so an awaitable that completes without suspending yields its value with
no suspension machinery. Only a genuine suspension records the
in-flight iterator and suspends the evaluator. The payload that escapes
to the event loop has therefore always been stepped once already. A
Koskari awaitable with an await suite is not eager-stepped; it is taken
on an await frame.

## elector

A handler chosen once for a site or an extent and tail-called on every
execution after, in place of the ladder the generic handler runs each
time: the project's answer to CPython's adaptive interpreter, which
rewrites the opcode in place. Here the instruction record is sealed
and never changes; the elected body lives in a writable home, a cache
slot on the code object (a cache-style elector, keyed on the operands
a site keeps seeing) or a field on a dyn node (a node-style elector,
fixed at the extent's push). The handler becomes a prologue that loads
the home and tail-calls, and the body carries its own guard; a guard
miss runs the generic body, counts toward a demotion, and a demoted
site re-elects on an interval. "Elect" is the one-time choice,
"the elected body" what runs. Reference: interpreter/electors.md.

## extent

A dynamic extent: the span of execution during which a construct is
active, represented by a node on the chain (a with body, a wind, a
parameterize, a loop). "Discardable extents" (NS, LOOP, FOREACH) are
those whose removal is pure reference release. The code object's
extent table describes each `PUSH_*`/`POP_*` pair statically.

## flatten (flattened)

Running koskari-defined callables and generators inside the consumer's
own evaluator invocation rather than through python protocol objects: a
generator's frames are spliced onto the consumer's chain and its
yields are delivered in-eval; a mapped koskari function's frame runs as
a child of the requesting step. No intermediary coroutine objects, and
awaits pass through invisibly.

## freeze (frozen)

What a koskari generator does at every yield: its frame chain detaches
from the running context into the generator node's own storage
(`GEN.active`). The next step re-splices (installs) it. Nothing may
assume a yielded generator is still on any chain. A try or finally
region freezes with the span it is in: it takes the exception it is
handling off the thread and holds it until it is installed again. A
region kept for a continuation freezes the same way, and each copy of
it is installed when it is attached.

## graft

Older transfer-plan vocabulary for attaching: splicing a cloned chain
segment onto another chain. Say "attach" and "seam": a goal attaches its
target to the seam, the caller's `dyn_top` for a delimited invoke or the
lowest common ancestor for an undelimited one. Reference: EVALUATOR.md §6.

## host (host context)

The adapter-owned `KosContext` that python-facing adapters (the async
stepper, the KosPyIter) create to drive a provider that has no
durable context of its own. Discarded and rebuilt after a completion at
its root.

## install

Filling a prepared frame with runnable work. A callable's install slot
(`kc_vinstall`) installs the frame it needs
(`KosContext_InstallCallFrame`, `KosContext_InstallNativeFrame`)
or completes in hand;
a generator install (`kos_dyn_gen_install`) re-splices a frozen chain;
a resume-frame install (`KosResumeFrame_Install`) pushes a code-less
frame for a resume to be set on. "Installed work" is work now runnable
on the chain, as opposed to work completed synchronously.

## keep (kept)

What a shift's abort does with the nodes it leaves: each one comes off
the chain as a transfer has it leave (a wind's after aside runs, a
param puts the outer cells back) and is linked into the continuation
as its template instead of being freed. A kept node never runs again;
each call of the continuation clones the template. Contrast: clone
(copy a node that stays where it is), freeze (a generator's span
detached to be installed again). Reference: EVALUATOR.md §6.

## layout

The indentation-based surface syntax that the reader converts into
s-expression forms (`koskari/layout/handlers/`). A layout block is the
indented body under a form such as `if:`, `try:`, or `define`.

## native program (historical)

C code that owned a whole frame on the chain through a static
`KosNativeProgram` descriptor and a typed-event handler. Replaced by
resumes (below); the term survives only in archived design notes.

## obligation

What a WIND or WITH node owes when it is unlinked, held in the node's
one `KosObligation` slot: a VALUE (the body result), an EXCEPTION set
aside while the after segment or `__exit__` runs, or a RETURN crossing a
leave in flight. Released at unlink by kind and by event. Reference:
EVALUATOR.md §6.3, interpreter/extent-wind-unwind.md.

## provider

A KosIter provider: a type whose `kos_iter` suite carries `ki_step`,
making it steppable in-eval by the iteration opcodes and the python
adapters. Current providers: the koskari generator, KosMap, KosFilter.

## resume

The `fn` of a `KosResumeKind` set on a frame (`resume_kind`,
`resume_state`) -- a code-less step frame, or a bytecode frame halted
on a for-each step, a next request or a yield-from -- to receive
exactly one delivery: a call's settled result, a callee's
return, an iteration element, or an awaited value. Invoked with the
value, or with NULL and an exception set when the operation failed.
Set through the CPS entries `KosContext_Call` and
`KosContext_NextResume` (`KosContext_NextResumeRequest` for an iterator
already set in a request); the map and filter steps are built from them.
Reference: EVALUATOR.md §8.2.

## special (special form)

A form the compiler handles structurally rather than as a call
(`koskari/compile/specials/`). Contrast macros, which rewrite forms
before compilation.

## stored obligation

An obligation stored on a WIND or WITH node while its after segment or
`__exit__` runs: the raise walk stores the exception, the return walk
the value. Reference: EVALUATOR.md §4.4, §6.3. Iteration and await
suspension are not stored obligations; say "suspended" or name the
mechanism.

## span

A generator's chain at rest off the chain between installs, from its
head down to its root frame, each node's outward effect taken out and
listed; it rests in the generator's `KosGenState`.

## started (suspended, active)

The states a Koskari coroutine's or generator step's chain can be in
when it is neither fresh nor done. Suspended: at rest on the object's
own context, at a Python await or a yield, with nothing running on it;
whoever stepped it there steps it on, and a Koskari await of it is
refused, as CPython refuses a second awaiter. Active: on its own
chain, being evaluated under a Python drive; every entry from anywhere
is refused as already in progress until the drive returns. A fresh
coroutine or step a Koskari await takes runs on the awaiter's chain,
and the object is done, or the stepper spent, from the take.

## suite

One of the inline interface structures embedded in a
`KosEvaluatedTypeObject`: the call suite (`KosCallSlots`, `kc_` slots),
the iter suite (`KosIterSlots`, `ki_` slots) or the await suite
(`KosAwaitSlots`, `ka_` slots, whose defining slot is a resume kind run
on the await frame). Membership in a family is by its defining slot,
not by pointer presence.

## threaded dispatch

Opcode execution as a chain of guaranteed tail calls: each handler ends
in a `RESULT_*` macro that tail-calls the handler recorded in the next
instruction (`KosOp.fn`), and control returns to `koskari_eval`'s
trampoline only on a signal. Requires a compiler with musttail (clang,
or GCC 15+). Reference: EVALUATOR.md §1.2, §2.5.

## seam

The node a transfer goal leaves down to and attaches its target to: the
caller's `dyn_top` for a delimited invoke (nothing leaves), the prompt
for an abort or a shift's abort (which attaches the handler's frame
above it), the root GEN for a foreign cc-unwind, an undelimited invoke's
lowest common ancestor with the template (matched by node id and
phase), or NULL when an undelimited invoke's chains share no node and
the whole chain is replaced. Reference: EVALUATOR.md §6.2, §6.4.

## transfer goal

The record a continuation invoke or a shift's abort pushes and the
evaluator's prologue drives to move execution between chains: where control is going (seam,
target clone, payload, resume pc), never what to do. The driver
re-derives LEAVING, ATTACHING, ENTERING, and DELIVERING from the live
chain on every pass. Replaced the transfer plan's precomputed step list.
Reference: EVALUATOR.md §6.

## waiting goal

A transfer goal waiting on a node whose leave or enter is in flight:
a wind's segment frame, or a with's enter or exit call or its
awaitable, is running, the node carries
`KOS_DYNF_GOAL_WAIT`, and the goal acts again only when `dyn_top` is
back at that node. A raise leaves a waiting goal in place while that
work is above the node, and frees it when the raise walk unlinks the
node. Reference:
EVALUATOR.md §6.2. Iteration and await suspension are "suspended",
not waiting.
