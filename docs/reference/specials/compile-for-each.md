# compile/for-each
**Symbol:** `compile/for-each`

**Syntax:** `(for-each [BINDING EXPR] BODY... [else: ELSEBODY...])`

**Use-case:** Iterate over the sequence produced by EXPR, binding each element
to BINDING and evaluating BODY on each iteration. Supports `compile/break` and
`compile/continue` inside the body. An optional trailing **`[else: ELSEBODY...]`**
keyword clause runs only when the iterator is exhausted naturally (i.e. not via
`compile/break`); its value becomes the loop's expression value. Without an
else clause the loop's value is the value of its last iteration: the body's
last form, or the value given to `compile/continue`; `None` when the
sequence was empty. `(break VAL)` makes VAL the loop's value. In block
syntax, the same clause comes from an `else:` peer; see
[layout/while](../layouts/layout-while.md) (shared `layout_loop` handler for
`for-each` and `while`).

EXPR may be a sync or an async iterable. One that is both is iterated
through its async methods, and through its sync methods on the demand
path; see
[Iteration verbs](object-operators/index.md#iteration-verbs).

**Behaviour:** Compiles EXPR (the iterable), then emits PUSH_FOREACH, whose
break target is the instruction after the matching POP_FOREACH. The continue
target (first instruction after PUSH_FOREACH) is
ITER_NEXT. On each iteration, ITER_NEXT pushes the next value or jumps to the
else label on exhaustion. The value is stored with VAR_STORE into the binding
name, or unpacked into the names of a pattern. The body is compiled with
`helper_begin`; CONTINUE 1 gives the body's value to the region as the
iteration's value and jumps back to ITER_NEXT.

When an else body is present, the else label is at CLEAR_FOREACH, which
disables the region; the else body is compiled next and POP_FOREACH delivers
its value from the region's stack; a `compile/break` or `compile/continue`
written in the else body belongs to the enclosing loop, since this one has
finished. When there is no else body, the else label is at POP_FOREACH, which
pushes the region's result
(the value of the last iteration, or None when there was none). User
`compile/break` from the
body leaves the loop at the instruction after POP_FOREACH, and its value,
None for a bare `(break)`, is the loop's value.

**Examples:**

```koskari
;; Basic iteration
(for-each [i items]
  (append result i))

;; Else fires when iterator exhausts without a break
(for-each [i items]
  (cond
    [(> i 4) (break)]
    [else: (append result i)])
  [else: "finished"])

;; Break with a value
(for-each [i items]
  (cond
    [(== i target) (break "found")]
    [else: None]))
```

**Also:** layout handler [`for-each`](../layouts/layout-for-each.md).
