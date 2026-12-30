# compile/let-syntax

**Symbol:** `compile/let-syntax` (surface: **`let-syntax`**)

**Syntax:** **`(let-syntax NAME TRANSFORMER body ...)`**, with the same
transformer heads as [`syntax`](compile-syntax.md), `bare-syntax` included.

**Behaviour:** **`special-rules`** compile special (not a source rewrite macro).
At expand time it builds the transformer form **`syntax`** would compile,
the name placed after the transformer's head, runs **`full_compile`** on
that spec and
evaluates the resulting expression to obtain a **`Syntax`** transformer. The body
is compiled with the transformer visible, ahead of the module's
transformers. Nested **`let-syntax`** shadows outer bindings. The
transformer is discarded when the body compile finishes; nothing is stored
in the module namespace.

The transformer is a rewriting rule for the body, not a macro of the
module. A name its template uses but does not bind is read where the rule
is used, so a binding of that name inside the body is the one the template
reads:

```koskari
(var slices 8)
(let-syntax count-slices
  (syntax-rules []
    [(count-slices) slices])
  (let [[slices 2]]
    (count-slices)))
;; => 2
```

A `macro-rules` or `macro-match` body runs while the enclosing form is
being compiled, so it sees the module's bindings and not the locals of a
function the `let-syntax` sits in.

## Example

```koskari
(let-syntax twice
  (syntax-rules []
    [(twice x) (+ x x)])
  (twice 5))
;; => 10
```

A procedural transformer:

```koskari
(let-syntax twice
  (macro-rules []
    [(twice x) `(+ ,x ,x)])
  (twice 5))
;; => 10
```

Nested shadowing:

```koskari
(let-syntax twice
  (syntax-rules []
    [(twice x) (+ x 1)])
  (let-syntax twice
    (syntax-rules []
      [(twice x) (+ x x)])
    (twice 3)))
;; => 6
```

## Related

- [compile/define-syntax](compile-define-syntax.md)
- [compile/extend-syntax](compile-extend-syntax.md)
- [compile/inline-macro](compile-inline-macro.md)
- [Macros and hygiene](../../guide/macros-and-hygiene.md)
