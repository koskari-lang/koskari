# Interpreter Architecture

This directory documents the interpreter implementation, including bytecode format, compiler design, and evaluation model.

## Compiler

The Koskari compiler lives in `koskari/compile/`. Implemented special forms, the macro
pipeline (reader macros, `define-syntax`, **`compile/syntax-*`** /
**`compile/macro-*`**), and compiler optimizations are documented in
[SPECIALS.md](../SPECIALS.md). For the historical python-sibilant (CPython bytecode)
pipeline and sibilant-ceval migration notes, see
[archive/compiler-python-sibilant-historical.md](../archive/compiler-python-sibilant-historical.md).

The former one-page stub [archive/compiler.md](../archive/compiler.md) is archived
(superseded by this section and SPECIALS.md).

## Contents

- **bytecode.md**: Bytecode format and opcodes (implemented in `koskari/lib/bytecode.c`): the 32-byte instruction record and the resolved extras row -- design record [archive/resolved-operands.md](../archive/resolved-operands.md); extent/location tables — archived spec [archive/bytecode-metadata-tables.md](../archive/bytecode-metadata-tables.md)
- **lib-lifecycle.md**: The `koskari.lib` module lifecycle: process statics, an init that runs again after a clear and is not supported over live statics, no teardown from the module slots, an explicit clear for a host of its own
- **electors.md**: Electors — handlers elected once for a site's operands (cache slot) or an extent's fixed fact (dyn node) and tail-called thereafter; built on YIELD_FROM (node-style) and on OBJECT_OPERAND and the in-place families (cache-style, int bodies); float and string bodies, the compare family, FOREACH, and the return arm remain
- **[archive/bytecode-finalization.md](../archive/bytecode-finalization.md)** (archived): Final form phase design — collect/size/allocate/emit pipeline, identity-based cpool dedup, unified block with extra table; implemented in `bytecode.c`
- **evaluator.md**: Evaluation model and drive loop (eval.c); KosCoroutine and run-code-as-coroutine (func.c)
- **[archive/shortcut-jump-threading.md](../archive/shortcut-jump-threading.md)** (archived): a processor pass rewriting a `JUMP_AND`/`JUMP_OR` that targets a conditional jump into that jump, so each `and`/`or` clause in test position fuses to its `CHECK_*` form; implemented in `processor.py`, with the negate flag on the compare checks and the feeder-fused branch opcodes
- **[EVALUATOR.md](../EVALUATOR.md)**: Evaluator operation diagrams, threaded dispatch and the trampoline, opcode signaling, exceptions, transfer goals, tail calls, call installs, CPS resumes, and play-by-play scenarios
- **[archive/threaded-dispatch.md](../archive/threaded-dispatch.md)** (archived): the musttail-threaded dispatch design, implemented; **[archive/cps-consumer-api.md](../archive/cps-consumer-api.md)** (archived): the continuation-passing Call/Next entries, implemented; **stencil-compilation.md** builds on both
- **[archive/iteration-yield-boundaries.md](../archive/iteration-yield-boundaries.md)** (archived): YIELD vs YIELD_FROM vs PUSH_FOREACH/ITER_NEXT — implementation map, underlying calls, consolidation proposals
- **[archive/opcode-eval-helpers-inventory.md](../archive/opcode-eval-helpers-inventory.md)** (archived): Static helpers in `eval.c` and opcode `.c` files — opcode cross-reference, redundancies, suggested public names for native/runtime API
- **execution-invariants.md**: Koskari execution model invariants and design commitments
- **[archive/generator-extent-freeze.md](../archive/generator-extent-freeze.md)** (archived): extents across a generator yield -- the question of whether WIND and WITH need a leave and re-enter walk without unlinking; resolved, a yield leaves each `dyn-wind` and `dyn-with` in the span and the next step enters it again
- **[archive/yield-from-close.md](../archive/yield-from-close.md)** (archived): closing a delegate through yield-from -- the question of whether GeneratorExit should route through the resume like every other throw; resolved, it does, and the throw kind awaits the delegate's close
- **[archive/form-owned-close.md](../archive/form-owned-close.md)** (archived): a form that controls an iteration (`for-each`, `yield-from`, the transforms) closes an iterator it holds alone at its own early exit, flattened; withdrawn except for `yield-from`, since CPython's loops and transforms close nothing, with **[archive/form-owned-close-plan.md](../archive/form-owned-close-plan.md)** recording what was built, what was taken out and what stands
- **generator-return-value.md**: a generator's `(return v)` reaches every consumer that reads an iterator's end -- `(next g)`, Python consumers, and `yield-from`, which evaluates to it (built)
- **dunder-flattening.md**: an instruction that reaches a dunder calls it on the running evaluator -- one lookup at the site, a resume on the instruction's own frame, CPython's dispatch rule carried by the instruction; nine stages from item access to construction (plan)
- **[archive/capture-across-steps.md](../archive/capture-across-steps.md)** (archived): continuation capture across a step in flight -- one contract for a resume kind, a node kind and a provider under capture and application; a transform's step frame and a request waiting on its source's iterator held by their kinds' capture and apply, `yield-from` a step kind, the frame beneath a generator restored by an application, and a `call/cc` capture across a generator (0.4.0)
- **[archive/generator-method-flattening.md](../archive/generator-method-flattening.md)** (archived): `send`, `throw`, `close` and `__next__` called from Koskari on a generator's iterator or step awaitable reached the Python entry and ran a nested evaluator; resolved, those methods are native callables whose install puts a resume on the calling evaluator, a class's Koskari iterator methods are called there, and the instructions that take an iterable whole collect it by requests
- **pair-const-opcodes.md**: PROPER_CONST, BRACKET_PROPER_CONST, CONS_CONST and BRACKET_CONS_CONST, pair builders fed from a pool tuple so quoted and quasiquoted lists render down over their constant elements in one row (idea)
- **[archive/module-dict.md](../archive/module-dict.md)** (archived): a Koskari module's `__dict__` must be a dict for exec, eval, dataclasses and typing; resolved with `ModuleNamespace` as a dict subclass and the module type as a `types.ModuleType`
- **opcode-sizing.md**: per-handler code size joined with per-opcode timing (`make opsizing`, `design/perf/opsizing.tsv`); how to read the table and how to measure a change
- **demand-evalex-phase1.md** / **demand-evalex-phase2.md** (archived under [archive/](../archive/)): demand in-eval denial and call flattening — see [EVALUATOR.md](../EVALUATOR.md) §7 and the archived [archive/demand-wrapper.md](../archive/demand-wrapper.md)
- **python-boundary.md**: the Python-to-Koskari call boundary -- per-call ledger of the sync and async entries, the callee as the root frame, the root-frame cache for the general shape (implemented), the minted domain replaced by a per-thread default domain (implemented), `KosBoundMethod` vectorcall (implemented), removing `KosEvalState` in favour of `KosContext` alone (implemented), one thread-record resolution per boundary call (implemented), the exception-state swap only when something is held (implemented), the async entry building its frame and context at first send and releasing both at completion, with a context freelist (implemented), and the frame cache serving every call shape (implemented)
- **[archive/introspection-trace.md](../archive/introspection-trace.md)** (archived): the TraceView snapshot proposal, never built; the live views are `Context.snapshot()` and `__koskari_dynchain__`
- **[archive/callcc.md](../archive/callcc.md)** (archived): call/cc and delimited continuation implementation as it stood before the abort-first redesign; see [EVALUATOR.md](../EVALUATOR.md) §6
- **[archive/delimited-continuations.md](../archive/delimited-continuations.md)** (implemented; archived): abort-first shift with the handler on the prompt, prompts found by tag and position, no instance ids or stored return frames, one application path; tagged `reset-at`/`shift-at` surface; deletions and migration order
- **[archive/delimited-invoke-model.md](../archive/delimited-invoke-model.md)**: two-path delimited invoke (in-place Path A / bounded PUSH Path B) -- archived and superseded: every invoke now attaches a fresh copy on the caller ([EVALUATOR.md](../EVALUATOR.md) §6.4); see also [archive/exception-patchup.md](../archive/exception-patchup.md) for the raise-path model
- **[archive/kospartial.md](../archive/kospartial.md)**: partial application — implemented as the standalone native `KosPartial` (duck-typed, not an `isinstance` match); archived
- **[archive/kosproperty.md](../archive/kosproperty.md)**: KosCallable-aware **`property`** — auto **`Demand`** wrap on accessors; implemented and archived
- **[archive/evaluator-token-continuation.md](../archive/evaluator-token-continuation.md)** (archived): Evaluator token + continuation application model (KosEvaluatorToken, KoskariContinuationApply)
- **[archive/gil-cooperation.md](../archive/gil-cooperation.md)** (archived): GIL cooperation design — domain-TLS counter + timer, maybe_cooperate/ensure_gil, candidate call sites, and cost–benefit of options
- **kio-format.md**: `.kio` compiled cache format — binary file layout, softened/hardened serialization levels, constant pool policy, `TaggedTuple`, cache invalidation, and loader algorithm
- **kio-setuptools-build.md**: `.kio` precompilation during `bdist_wheel` (sdist `.ki` only; wheel adds `.kio` beside `.ki`), loader preference, and why not `__pycache__`
- **[archive/scratch-slots.md](../archive/scratch-slots.md)** (archived): a pool of scratch tokens a fragment hands out for a special's extent and reuses across non-overlapping uses (tier 1), their own tuple on the spec so they leave the locals set (tier 2), and a scratch node with its own instructions as an optimization to measure (tier 3); the match temporaries as the first user (rejected)
- **[archive/matcher-bytecode.md](../archive/matcher-bytecode.md)** (archived): the matcher lowered to evaluator instructions -- one lowering from the frozen tuple to a standalone `Function`, a module's lambda or an inline fragment, pull and peek instructions over fast-slot cursors, failure edges in place of the change log, the fused instruction shapes with their VAR and FAST twins, the matcher compiler's three lifetimes and the `Syntax` dispatcher, and the stages that replaced the engine (implemented)
- **[archive/matcher-callable.md](../archive/matcher-callable.md)** (archived): the matcher as the `Function` its lowering builds -- no Matcher type, a gensym formal, compile at build, each `Syntax` arm tried through its own function by a shared first-match function, the frozen tuple an internal handoff (implemented)
- **[archive/matcher-core.md](../archive/matcher-core.md)** (archived): the matcher core redesign -- every node against a cursor, no peek mode or width shortcuts, reservation by a bounded cursor, captures held in variably sized marks on the operand stack, the instruction set and per-node lowering, a differential harness against master, and a phased implementation plan (implemented)

Completed design drafts (historical) live under **[archive/](../archive/)** — e.g.
`dynamic-node-unified-api.md` (partial dynnode migration spec), `compiler.md` (stub),
`dynnode-event-model.md`, `yield-from-execution-model.md`,
`yield-from-revamped-operational-model.md`, `eval-loop-mode-refactor.md`, `eval-result-unification.md`,
`demand-evalex-phase1.md`, `demand-evalex-phase2.md`,
`interrupted-transfer-plans.md`, `bytecode-metadata-tables.md`,
`domain.md` and `domain-task-isolation.md` (Domain / per-context parameter refs),
`node-owned-operand-stack.md`, `kos_eval_state_api_migration.md`,
`kosevent-elimination.md`.

## Implementation Status

| Component | Status | Files |
|-----------|--------|-------|
| Bytecode storage | Implemented | `bytecode.c`, `bytecode.h`, `opcodes.incl` |
| Opcode definitions | Implemented | `opcodes.incl` |
| Evaluator core | Implemented | `eval.c`, `eval.h` |
| KosCoroutine / run-code-as-coroutine | Implemented | `func.c`, `func.h` |
| Opcode dispatch | Implemented | `eval.c` (per [OPCODES.md](../OPCODES.md) §1.6) |
| Continuation support | Implemented | `eval.c`, `eval/eval_chain.c`, `dynchain.c`, `dynchain/xfer_plan.c` |
| Compiler | Substantially implemented — see [SPECIALS.md](../SPECIALS.md) | `koskari/compile/compiler.py`, `koskari/compile/specials/` |
| `.kio` cache format | Design only | `design/interpreter/kio-format.md` |
