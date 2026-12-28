# Flattening dunder operations

**Status:** plan, 2026-12-24. Not implemented. Nothing in it has been
run; the site inventory was read from the code, and CPython's dispatch
rules are stated from knowledge and must each be proven by running the
same scenario as plain Python before it is coded.

**See also:** [../FLATTENING.md](../FLATTENING.md) (the invariant and
the current list of what does not flatten),
[electors.md](electors.md) (the cache slot and elector contract),
[resumable-reads.md](resumable-reads.md) (the storage side: slot reads,
writes and clears through every ref type).

## Goal

Everything the evaluator itself invokes that can run Koskari code or a
Python async function goes through the evaluator's own call and await
path. No exception by instruction, ref type or dunder.

Two sets of changes work toward it:

1. **Dunder operations** -- this note.
2. **Storage access through named positions** (VAR and FAST loads,
   stores and clears, through every ref type, suspending at any
   dereference of a fused instruction) -- `resumable-reads.md`, to be
   widened.

Dunders come first:

- Attribute and item refs are dunder operations underneath, so storage
  access cannot be complete for every ref type until the attribute and
  item verbs flatten. The dunder work needs nothing from the storage
  work.
- Most dunder operations are an instruction's last step, so the resume
  takes the delivered value, finishes and threads on. The storage work
  adds several lookups per instruction on top of that.
- Slot loads are the hottest code in the evaluator. They get the
  mechanism after it is proven elsewhere.

The cost of this order: the fused `FAST_*` and `VAR_*` forms are
touched twice, once for their final operation and once for their
lookups.

## What exists today

- **Every dunder reached from an instruction nests.** The instruction
  calls a CPython API, the slot calls the `Demand` wrapper, and that
  makes a new context and runs `koskari_eval` (`demand.c`,
  `demand_run_koskari`). A `shift` inside the dunder cannot reach a
  `reset` outside it.
- **The same method called by name already flattens.**
  `(o.__getitem__ k)` through `CALL_ATTR` installs the `Demand` on the
  running evaluator (`demand_kos_vinstall`, with a fast arm in
  `kos_call_method_known`), with the frame marked `KOS_FRAME_DEMAND`.
- **The mechanism is built.** `KosContext_CallMethod` takes a resume
  kind set on the calling frame; operands stay on the operand stack;
  the result arrives in the frame's pending slot; the handler ends in
  `RESULT_ENTRY`. `OBJECT_NEXT`, `OBJECT_SEND` and for-each use it for
  a class's Koskari `__next__`.
- **Detection is built.** Those sites look the method up on the
  receiver's type (`kos_instance_iter_target`), test it for a Koskari
  callable, bind it to the receiver (`bind_special_method`), and keep
  type, version and method in the site's `KOS_CACHE_METHOD` slot when
  the method needs no `__get__` and its type cannot change. Nothing is
  written on the class.
- **The demand mark refuses only an await.** Yield and continuation
  capture are not refused (`eval_event_await`).

## Rule

An instruction that reaches a dunder makes the call `CALL_ATTR` would
make of that method, on its own frame, with CPython's dispatch rule for
the operation around it. Three tiers, decided where the call is made:

1. **Our own types** answer through their suite, as now.
2. **A Koskari callable found on the type** is installed in the running
   evaluator.
3. **Anything else** takes CPython's slot in hand, as now.

Consequences:

- **`Demand` stays on class dunders.** A dunder called by an
  instruction runs flat under the demand mark, so an await inside it is
  refused, as `(o.__getitem__ k)` is today. Continuation capture is not
  refused, so a `shift` inside a dunder reaches a `reset` outside.
  Calling the inner function instead, so a dunder body can await, is a
  one-place change at the call entry and is the maintainer's to rule.
- **A dunder that is a Python function is a Python call.** Its result
  is delivered as `CALL_ATTR` delivers a Python method's result, so a
  coroutine from an `async def __getitem__` is awaited in place. This
  is a behaviour change. A builtin container's stored value stays a
  value.
- **The limit is where CPython's C code is the caller** and no
  instruction step exists to resume: a dict probe's `__eq__` and
  `__hash__`, `sorted`'s key, a builtin container comparing its
  elements, `__del__`. Where an instruction can make the call itself
  first, it does.

No flag, slot, sentinel or registry per dunder per class. Whether a
call can flatten is found at the site: uncached by a type lookup, cached
through the site's slot.

## Core (stage 0)

**One lookup.** Generalise `kos_instance_iter_target` to any dunder
name: the Koskari callable found on a type, bound to the receiver by
`bind_special_method`. A
static type answers with no lookup. Sites with a method slot cache the
answer under type and version; sites without one look up each time, on
the path that already calls into CPython.

**One call.** `KosContext_CallMethod` with a resume, as iteration uses.
No new entry.

**Helpers gain one answer.** Each helper that holds a protocol call
(`kos_item_load`, `kos_compare_chain`, `kos_operand_reduce` and the
rest) can answer "continues: call installed, resume set", beside done
and error. The handler ends in `RESULT_ENTRY`. `KosItemCode` and the
iteration request already have this shape.

**A few resume kinds, not one per opcode.** State is a small integer;
the instruction is the frame's acting pc.

| Kind | On delivery |
|---|---|
| push | drop `state` stack operands, check the result, push it, thread on |
| discard | drop `state` operands, thread on (stores, clears) |
| truth | take the result's truth, then jump or thread on by the instruction |
| phase kinds | one per later phase of a multi-step rule |

Each takes a call's result, so a delivery not yet awaited is awaited in
place before the resume runs, and a failure arrives as NULL with the
error set.

**Operand rule.** A single-call operation releases its owned operands
once the call is installed; the callee holds its own. A multi-step
operation first puts every operand it needs again on the operand stack,
on the cold path only, and its last kind drops them. The stack grows on
demand, so no compile-time depth figure is involved. A capture clones
the resume by sharing.

**Result checks move to the finish.** What CPython's slot wrappers
enforce is enforced by the kind: `__bool__` returns bool, `__len__` a
non-negative index, `__hash__` an int, `__str__`, `__repr__` and
`__format__` a str, `__init__` None, `__contains__` is truth-tested.

**Hot paths.** Elected bodies and inline fast arms (exact int, float,
str, list, tuple, dict, cached fields) are untouched. The new test sits
on the path that already calls CPython's protocol function.

## Stages

| # | Family | Sites | Dispatch rule to reproduce |
|---|---|---|---|
| 1 | Item get, set, delete | 3 helpers in `eval/eval_item.c`, 2 generic elector bodies, 1 store macro; about 100 handlers gain the "continues" branch | `__getitem__`, `__setitem__`, `__delitem__`; `__missing__` on a dict subclass; `__class_getitem__` on a type |
| 2 | Attribute get, set, delete | 12 get, 6 set, 7 delete sites, inline per handler; the first step is one helper per verb | data descriptor, instance, non-data descriptor; `__getattribute__` then `__getattr__` on AttributeError; `property` and `KosProperty` getters; `__get__`, `__set__`, `__delete__` |
| 3 | Truth and length | `kos_object_truth`, `kos_object_not`, 12 jump handlers, `OBJECT_NOT`, `OBJECT_TRUTH`, `OBJECT_LEN`, the with-exit test | `__bool__`, else `__len__` |
| 4 | Comparison | `kos_compare_chain`, `kos_compare_reduce`, six `SWITCH_EQ*`, `MATCH_LITERAL`, `MATCH_SAME` | reflected order with subclass priority, NotImplemented, default `__ne__` from `__eq__`, identity default; `in` through `__contains__` else iteration; `__instancecheck__`, `__subclasscheck__` |
| 5 | Operators | `kos_operand_reduce`, `kos_inplace_reduce`, `reduce_slow`, 11 generic elector bodies, `OBJECT_BIT_INVERT`, `OBJECT_DIVMOD` | left then reflected, subclass priority, in-place then binary fallback, three-argument power |
| 6 | Conversion | `KosUtils_Repr`, `KosOperator_BuildStr`, six format handlers, `OBJECT_DIR` | `__kos_repr__` and registry handlers, `__str__` falling back to `__repr__`, `__format__` |
| 7 | Compound instructions | attribute and item `*_INPLACE` (23 handlers), `*_TAKE`, `SWITCH_EQ_*_ATTR` | get, operate, set as three phases; get then delete; get then compare |
| 8 | Sequence access outside the item family | iteration over a class with only `__getitem__`, length hints where the collector is bypassed, `MATCH_NEXT`, `MATCH_TAIL`, `MATCH_SPAN`, `MATCH_KEY`, `MATCH_FIELD_*`, `COMBINE_KWDS` | sequence iteration by index until IndexError; `keys` and `get` called flat |
| 9 | Construction | type calls in the call core (4 sites), `RAISE` of a class, `BUILD_CLASS` | metaclass `__call__`, `__new__`, `__init__` only when `__new__` returned an instance; `__prepare__`, `__mro_entries__`, `__set_name__`, `__init_subclass__` |

Notes:

- **Stage 1 first.** Item access is already centralised, and it proves
  the core.
- **Stage 2 touches `CALL_ATTR`.** `resolve_named_attr_slow`
  (`eval/eval_cache.c`) calls `tp_descr_get` and `PyObject_GetAttr` in
  hand at three points, so a method reached through a Koskari
  descriptor or `__getattr__` nests today before the call starts.
- **Folds move their accumulator.** A reduce over N operands keeps its
  running value in a C local (`reduce_slow`). On the flat path it is
  written over the operand already consumed, and the phase kind's state
  is the operand index. Compare chains carry the index the same way.
- **Stage 4 has nested truth tests.** A rich comparison's result is
  truth-tested inline (`kos_compare_chain`, `chain_compare`), so a
  compare can call `__lt__` and then `__bool__`. Stage 3's truth kind
  is the second phase.
- **Stage 6 removes the last `Koskari_DemandSync` reached from an
  instruction** (`KosUtils_Repr`, for a registry handler and for
  `__kos_repr__`). The recursive list, tuple and dict repr handlers call
  back into `KosUtils_Repr` per element from C, so they become
  element-by-element steps.
- **Stage 9 is the largest.** It replaces `type_call` for classes whose
  construction involves a Koskari callable. `type_new` calls
  `__set_name__` and `__init_subclass__` from C; flattening those means
  running the two hook passes from `kos_build_class`.
- **Refs.** `KosAttributeRef` and `KosItemRef` use the stage 1 and 2
  verbs. The storage work needs that from this one.

## Each stage's work

1. Run every dispatch rule in the stage as plain Python and record the
   outcome, including error types and messages.
2. Take the instruction-count baseline and the handler sizes before
   editing.
3. Add the lookup and the flat path inside the existing helper; add the
   "continues" branch to its handlers.
4. Tests, each with a Python twin where CPython has the shape:
   - the rule's ordering and fallbacks
   - a `shift` inside the dunder reaching a `reset` outside
   - a deep chain of dunder calls that returns or raises and never
     crashes
   - an await inside a class dunder refused, as by name
   - a Python `async def` dunder awaited
   - a method assigned after the class is built, and one on a class
     declared in Python
   - a continuation captured mid-operation and applied twice
5. Validate with `make test`, `make test-asan`, `make test-valgrind`
   and `make test-pyodide`. No fast handler grows, and the churn
   kernels do not move.
6. Move the family in `FLATTENING.md` from "not expected to flatten" to
   "flattens", and update the opcode pages.

## Removed by the end

- The dunder entries under "Not expected to flatten" and "Should
  flatten, does not" in `FLATTENING.md`, and the TODO entry "More
  dunders that flatten".
- `kos_instance_call` as a sentinel on `tp_call`: with construction and
  calls resolved by lookup, the call core needs no slot marker to
  recognise a Koskari `__call__`.
- The second copies of "call a Koskari method of an object" in
  `eval/eval_iter.c` and the call core, folded into the one lookup and
  the one call.

## Not yet established

- The count of handlers per stage that need more than the one added
  branch.
- Whether the item handlers' finish is the shared push and discard
  kinds in every case, or whether the forms that replace two stack
  operands need a third.
- CPython's error messages for exhausted operator and comparison
  fallbacks, which the flat path must reproduce.
