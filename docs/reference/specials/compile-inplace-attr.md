# compile/inplace-attr
**Symbol:** `compile/inplace-attr`

**Syntax:** `(inplace-attr OP OBJ ATTR VALUE...)`

**Use-case:** In-place update of an attribute: load the current value of ATTR on
OBJ, compute `current OP VALUE`, and store the result back. Equivalent to
augmented assignment on an attribute (`obj.x += 1`). ATTR must be a symbol.

Normally written as **`(inplace OP (attr OBJ ATTR) VALUE)`** -- the
**`compile/inplace`** macro extension expands attribute forms to this special.

**Behaviour:** Evaluates OBJ once, then the VALUEs, and updates the attribute
with one instruction: VAR_ATTR_INPLACE when OBJ is a symbol, ATTR_INPLACE
otherwise. A symbol OBJ is fetched when the instruction runs, after the VALUEs.
The operator is the in-place one, so a mutable value such as a list or set is
updated in place. Multiple VALUEs reduce left to right, except for `**`, which
takes exactly one. The form evaluates to None.

**Supported operators:** Same set as [`compile/inplace`](compile-inplace.md).

**Examples:**

```koskari
(inplace + (attr obj count) 1)
(inplace // (attr totals divisor) step)

;; Direct use
(inplace-attr + obj total amount)
```
