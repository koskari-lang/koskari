# KOS_OP_TAIL_CALL_ATTR_STAR
- **Style**: EXTRA. Schema: ATTR (attr name), COUNT (opa bitflags: 1 = has *args, 2 = has **kwargs), NOARG, NOARG. Two cache slots: the attr resolution, then how the `*args` iterator is stepped.
- **Stack**: Same layout and pop order as CALL_ATTR_STAR; the call is a tail call, so the caller's frame is reused rather than a new frame pushed.
- **Compiler form:** Promotion relabel of a tail-position CALL_ATTR_STAR; never emitted by a special.
