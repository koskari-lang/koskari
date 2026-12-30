# KOS_OP_MATCH_LITERAL

- **Style**: EXTRA (LABEL, CONST): label, constant.
- **Stack**: `[..., e]` -> `[..., e]`; jump to `a0` on a miss, `e` left either
  way.
- **Semantics**: `e` read through `Datum` must be the constant `a1`, a gensym
  whose base is `a1`, a keyword a template wrote that spells the keyword
  `a1`, or equal to `a1`. A constant that is `True`, `False` or
  `None` is never compared by equality.
- **Compiler form:** Emitted by the match compiler for a literal pattern,
  after the `MATCH_NEXT` that pulls the element or on a single value; the
  element's last use removes it.
