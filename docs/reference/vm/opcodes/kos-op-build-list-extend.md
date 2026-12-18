# KOS_OP_BUILD_LIST_EXTEND

- **Style**: NOARG.
- **Stack**: `[..., list, iterable] → [..., list]`. Extend the list in place from the TOS iterable (`PySequence_InPlaceConcat`, so any iterable the list API accepts); pop the iterable; leave the list. TypeError when the list slot is not a list. A list that another stack also holds -- a continuation captured while an element of the literal was being evaluated -- is copied first and the copy takes its slot, so each application of that continuation builds a list of its own.
- **Iterators**: an operand whose steps run Koskari code -- a generator, a transform, an async iterator, an instance of a class written in Koskari -- is taken one element at a time in the evaluator that runs the instruction, so a step may suspend the caller. The instruction then runs over the tuple of those elements. Any other iterable is read at once.
- **Compiler form:** `compile/#list` `*:` splat segment.
