# compile/syntax

**Symbol:** `compile/syntax` (surface: **`syntax`**)

**Syntax:** `(syntax NAME TRANSFORMER)` or
`(syntax NAME DOCSTRING TRANSFORMER)`, where **TRANSFORMER** is any of
the kinds [`define-syntax`](compile-define-syntax.md) accepts.

**Behaviour:** A `special-rules` compile special.
`(syntax NAME ...)` is `(define-syntax NAME ...)`: the transformer is
bound as `compile/NAME` in the module and applies to the forms compiled
after the binding is made.

A transformer is a module binding wherever the form appears. Inside a
body -- a function, a `let`, a class -- the binding is made when the
body runs. The body is compiled whole before that, so the forms of
that body do not see the transformer: a use of NAME there is a call to
whatever NAME is when the body runs. For a transformer of one inner
form, use [`let-syntax`](compile-let-syntax.md).

A transformer resolves its template's free names in its module,
wherever it is used and wherever it is defined. Its template does not
close over a body's locals. See
[Writing syntax for other modules](../../guide/writing-syntax.md).

**Examples:**

At top level:

```koskari
syntax twice:
  syntax-rules []:
    case (twice x):
      * 2 x

twice 4      ;; 8
```

Inside a function body the transformer is bound once the body has run:

```koskari
def install []:
  syntax twice:
    syntax-rules []:
      case (twice x):
        * 2 x

install
twice 4      ;; 8
```

## Related

- [compile/define-syntax](compile-define-syntax.md)
- [compile/let-syntax](compile-let-syntax.md)
- [compile/extend-syntax](compile-extend-syntax.md)
- [Hygiene](../../guide/hygiene.md)
