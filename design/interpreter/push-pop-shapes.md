# Node push and pop by shape

**Status:** investigative. Written 2026-09-27 after closing the loop-entry
item (commit 96e1cf42), which removed the per-execution extent lookup
from the region pushes. What remains of a loop entry's cost is the push
and pop machinery itself, and this note records the one idea for it
that survived the discussion, with its exact blast radius. Nothing here
is approved.

## The cost that remains

A probe on the current build (`with_loop` against `with_when`, one
`(while True ... (break))` per outer iteration against one `(when True
...)`): 22.5 ns against 12.9 ns per iteration, so 9.6 ns for a LOOP
push, a BREAK, and the pop it causes. Before 96e1cf42 the same figure
was 14.6 ns.

What `PUSH_LOOP` runs today, in order:

1. `kos_dynloop_new`: a node from the freelist, `kos_dynnode_init`
   (parent, kind, flags, caps, id, stack NULL, ns NULL), the two
   targets, `enabled`, `result` as None,
   `kos_dynnode_use_inline_segment`.
2. `kos_dyn_push`, which is the namespace fill then
   `kos_dyn_resync_after_push`:
   - the namespace fill: an incref of the live namespace into the node
     when it carries none.
   - `kos_dyn_resync_after_push`: the sync trace bracket; the frame
     branch (a frame takes its own registers, a region takes the live
     frame); the namespace fallback branch; the segment branch (own
     segment, or inherit the live block); the segment stamp
     (`kos_dyn_stamp_installed_segment`, recording the displaced block
     slot); then `kos_dyn_resync_apply`, which compares the frame
     against the live one, finds it equal for every region, and stores
     block and namespace.

What `POP_LOOP` runs: the top check, an incref of the result,
`kos_dyn_pop_loop`, which is `kos_dyn_commit_dyn_top` then the free.
`kos_dyn_commit_dyn_top` calls `kos_dyn_resync_after_pop`, which
derives `need_frame` (never true for a region), `need_block` (true for
a region that owned the live block), and the namespace reconcile
(always "unchanged" for a region, whose ns is a fill of the live one),
before reaching the block-only restore branch. The free decrefs the
result, releases the segment, decrefs the namespace fill, and returns
the node to the freelist.

Every branch in the push's resync and in the pop's derivation is
decided by facts fixed at construction: whether the node is a frame,
whether it owns a segment, whether its namespace is its own.

## The idea

Not a push per kind. `kos_dyn_push` and `kos_dyn_resync_after_pop`
keep their names, callers, and signatures, and each gains two arms
chosen by a fact the node already carries:

- **frame** (`KosDynNode_IS_FRAME`): today's path, unchanged.
- **region** (everything else): the namespace fill; if the node owns a
  segment (`KosDynNode_STACK` non-NULL), the segment stamp and the block
  store; the dyn top store. Frame, namespace register, code, and pcs are
  not touched. That is the region path today with the frame comparison,
  the namespace fallback, and the `kos_dyn_resync_apply` call removed.

For the pop: when the removed node is not a frame and the survivor is
its parent, restore the block from the removed segment's back link when
that segment was the live block, take the namespace from the survivor's
fill, and return; when the back link is missing (a cloned node grafted
by a continuation carries none), fall through to the walk that exists
today. The frame arm is today's code.

The shape is read from the node (`kind`, `stack`), not stored again. No
new caps bit, no new field.

**The stop rule.** No kind gets a push or pop function of its own. A
handler that knows its node's kind calls the same `kos_dyn_push`; the
gain is that the compiler folds the shape test when the constructor is
inlined beside it. A proposal for `kos_dyn_push_<kind>` is answered
with "which arm does it not fit, and why".

## What this does and does not touch

Does: the bodies of `kos_dyn_push`, `kos_dyn_resync_after_push`, and
`kos_dyn_resync_after_pop` in `dynchain.c`.

Does not: any constructor, any `_clone` constructor,
`kos_dyn_clone_copy_segment`, any handler, any node field, any opcode.

## Measurement

Baseline on a build proven current (touch `setup.py`, rebuild with a
`uv run` probe, confirm with `size` or `nm`): the probe above (9.6 ns
per entry), then fannkuch, nbody, binary_trees, list_each, and tree,
instruction and cycle counts, against `tmp/perfstat-3.8-after.log` or
its successor. The change touches no opcode form, so no new tests are
needed beyond `tests/lib/opcode/test_region_targets.py` and the
continuation suites, which exercise cloned regions.

## Related

- [electors.md](electors.md): the sealed instruction stream the region
  targets now point into.
- [call-path-followups.md](call-path-followups.md): the rule from the
  inlining item, which applies here too: keep loop bodies out of the
  RETURN and CALL handlers and the preserve-none trampolines.
