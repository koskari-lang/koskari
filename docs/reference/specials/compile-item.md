# compile/item
**Symbol:** `compile/item`

**Syntax:** `(item OBJ KEY ...)`

**Use-case:** Load the item at key KEY from OBJ (subscript/getitem). Two
or more keys are one tuple key: `(item OBJ A B)` is `(item OBJ #(A B))`,
as Python reads `obj[a, b]`. The same holds where the access is a place,
in `set!`, `inplace`, `del!`, `take!`, `ref` and `bind!`.

Normally written as a bracket suffix on the value: `OBJ[KEY ...]`
reads as this form, with a literal key, a computed key or several
keys. See [Suffix syntax](../grammar.md#suffix-syntax).

**Behaviour:** Compiles OBJ, then KEY, then emits ITEM, and the compress
pipeline folds a symbol OBJ and a constant or symbol KEY into the row
that names them (ITEM_CONST, ITEM_VAR, VAR_ITEM_CONST, VAR_ITEM_VAR, and
their FAST twins in a function body). When OBJ is a symbol and KEY is
neither a constant nor a symbol, the key compiles to the stack and the
special emits VAR_ITEM, which names the object, since no fold reaches
an object load behind a computed key. A named object or key is fetched
when the row runs.

**Examples:**

```koskari
vec[0]                             ; (item vec 0)
tbl[(compute-key)]                 ; (item tbl (compute-key))
grid[row column]                   ; (item grid row column)
(set! grid[row column] 0)          ; (set! (item grid row column) 0)
```
