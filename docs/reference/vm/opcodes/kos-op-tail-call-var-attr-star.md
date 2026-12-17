# KOS_OP_TAIL_CALL_VAR_ATTR_STAR
- **Style**: EXTRA. Schema: VAR (name for obj), ATTR (attr name), COUNT (opa bitflags), NOARG. Two cache slots: the attr resolution, then how the `*args` iterator is stepped.
- **Stack**: Same layout and pop order as CALL_VAR_ATTR_STAR; the call is a tail call, so the caller's frame is reused rather than a new frame pushed.
- **Compiler form:** Promotion relabel of a tail-position CALL_VAR_ATTR_STAR; lowers to TAIL_CALL_FAST_ATTR_STAR.
