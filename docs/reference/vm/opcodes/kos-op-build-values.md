# KOS_OP_BUILD_VALUES
- **Style**: EXTRA (`COUNT`, `CONST`, `NOARG`, `NOARG`). The row holds `a0` = number of positional values and `a1` = constant pool index of the keyword names tuple, empty when there are no keywords.
- **Stack**: `[..., p_0, ..., p_{n-1}, k_0, ..., k_{m-1}] -> [..., values]`. Pop the m keyword values and pair them with the names, pop the n positionals, and push a `values` object over both. With no keywords the object holds none; with n of 0 its positionals are empty.
- **Invariants**: The names are strings. A name that is not raises `TypeError: keywords must be strings`, as the `values` class does.
- **Compiler form:** `compile/#values`, and through it `compile/return` / `compile/yield` given a keyword, when no argument is a `*:` or `**:`. The `values` class is not read from the namespace and is not a constant.
