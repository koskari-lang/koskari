# KOS_OP_BUILD_LIST_APPEND

- **Style**: COUNT. Arg = number of values to append.
- **Stack**: `[..., list, v_0, ..., v_{n-1}] → [..., list]`. Append the top n values to the list at depth n, in place; pop the values; leave the list. TypeError when the list slot is not a list. A list that another stack also holds -- a continuation captured while an element of the literal was being evaluated -- is copied first and the copy takes its slot, so each application of that continuation builds a list of its own.
- **Compiler form:** `compile/#list` dynamic tail run of k. Nothing else emits it.
