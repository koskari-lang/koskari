# Writing Koskari source files: rules for agents

Normative parse-level rules for writing a syntactically correct `.ki`
file: the layout rules for lines, indentation, and blocks, and the
reader syntax that most often surprises a code generator. Every rule
here is about how source *reads*; a violation either fails with a
reader error or silently reads as something other than intended. For
the full syntax catalogue see [Grammar](../reference/grammar.md); for
semantic traps that parse fine, see [Pitfalls](pitfalls.md).

---

## A line is one form: count its elements

In layout (the default surface of a `.ki` file), each line is exactly
one form, and the number of elements on the line decides which form:

- **More than one element**: the line is an implicit call form.
  `f x` is `(f x)`.
- **Exactly one element**: the line is that expression alone, never a
  call. `x.strip` is one element, so it is the attribute read
  `(attr x strip)`; calling it takes explicit parens, `(x.strip)`.

```koskari
print "total:" n     ; two or more elements: (print "total:" n)
f x                  ; (f x)
(process items)      ; one element, a parenthesized form: itself
x.strip              ; one element: the attribute, NOT a call
(x.strip)            ; the call
total                ; a lone name with no bare form is a reference
return               ; expands to (return) via its bare form
```

The same count applies to every indented line under a header (next
section). A header ending in `:` takes each of its indented lines as
one argument, and each of those lines is still read by the rule
above:

```koskari
print:               ; (print foo bar baz): three one-element lines,
    foo              ; three arguments
    bar
    baz

print:               ; (print (foo bar baz)): one three-element line,
    foo bar baz      ; which is a call, so print gets ONE argument
```

The statement words `return`, `continue`, `break`, `raise`,
`yield`, and `pass` carry a *bare form*: the lone symbol expands to its call
form, so a `return` line returns None, a lone `raise` re-raises, and
`pass` is a no-op that evaluates to None.
Prefer the explicit `(return)` spelling anyway -- the
`compiler/bare-control-words` pragma can make the bare spelling warn
or error. Any other lone name is an ordinary variable reference
unless a syntax was defined with the `bare-syntax` kind; see
[Name resolution](../guide/name-resolution-and-prefixes.md).

## Trailing `:` continues a call; its absence ends one

A header line ending in `:` is not complete -- it keeps reading
arguments from the following indented lines, one argument per line,
recursively (a line ending in its own `:` opens a further nested
continuation). This rule is uniform across every header: `var`, `def`,
`set!`, `if`, `try`, `list-each`, any call at all. There is no
distinct "block" construct; a colon-terminated header plus its
indented lines *is* one parenthesized form, mechanically:

```koskari
var parts:
    list-each [x (range 0 10)]:
        + x 250
```

is identical to

```koskari
(var parts (list-each [x (range 0 10)] (+ x 250)))
```

A header line with **no** trailing `:` has already completed as its
own form, and nothing continues it. The reader enforces this through
indentation: the first line of a block body sets the body's indent,
every later line of that body must start at that same column, and a
top-level line must start at column 0. A deeper line beneath a
complete form is therefore a reader error, `unexpected indent`, not a
silent sibling:

```koskari
; WRONG: ReaderSyntaxError: unexpected indent -- compile_file src dest
; is complete, and nothing continues it
compile_file src dest
    source_filename: name

; WRONG: the same error; var parts is complete
var parts
    list-each [x (range 0 10)]:
        + x 250

; correct: parentheses span lines freely regardless of any colon
(compile_file src dest
    source_filename: name)

; correct: the trailing colon continues the call onto the body
compile_file src dest:
    source_filename: name
```

`var x` (bare, no colon, nothing after it) failing to attach a
value on the next line is this same rule, not a `var`-specific
exception: `var x` is already `(var x)`; the value has to be on
that line, or the header needs the trailing `:` shown above.

The `reader/indent` pragma governs the check: `error` (the default)
rejects the line, `warn` emits a SyntaxWarning and reads it as a
sibling form, and `ignore` reads it as a sibling form silently. See
[Pragmas](../guide/pragma.md).

## Keyword arguments in a block call

A line under a header that opens with a keyword is a keyword argument
to that header, not a call. One form after the keyword is the value;
several forms fold to a call. Ending the keyword's line with `:` makes
the block beneath it the value, and a bare `k::` makes the body a
`begin`:

```koskari
open path:                 ; (open path mode: "w" encoding: "utf-8")
    mode: "w"
    encoding: "utf-8"

dict:                      ; (dict a: (+ 1 2) b: (let [[x 1]] (+ x 2)))
    a: + 1 2
    b: let [[x 1]]:
        + x 2

dict:                      ; (dict a: (begin (log "computing") (+ 1 2)))
    a::
        log "computing"
        + 1 2
```

A head that gathers peers, such as `if` or `try`, cannot follow the
keyword on its line; nest it under `k::` instead. This splice belongs
to the default block layout, so it applies to any call written as a
block; a keyword line inside a body that is not a call, such as an
`if` arm, stays the pair `(k: value)` and fails to compile.

## The block colon is layout-only

The continuation rule above applies only to a `:` at the end of a
layout line. Inside parentheses -- where newlines and indentation are
already insignificant -- a `:` reads as an ordinary bare symbol
instead, and corrupts the form's argument positions:

```koskari
; WRONG: `:` becomes an argument of unless
(unless (None? x): (handle x))

; correct s-expression form
(unless (None? x) (handle x))

; correct layout form
unless (None? x):
    handle x
```

## Brackets are not lists

`( )` and `[ ]` read with the same grammar into the same structure;
`[1 2 3]` is a call of `1`, not a list. Collection literals use the
hash forms.

```koskari
#[1 2 3]        ; list
#(1 2 3)        ; tuple
#{"a": 1}       ; dict
#{}             ; empty dict; likewise #[] and #() -- prefer these
                ; over (dict), (list), (tuple)
```

See [Brackets and the call convention](../guide/brackets-and-call-convention.md).

## Whitespace is the only separator

The comma is an ordinary atom character: `#[1, 2, 3]` reads three
comma-bearing atoms, not a three-element list. Never write commas
between elements or arguments.

## Strings do not concatenate by adjacency

Two adjacent string literals are two separate forms (and on one layout
line, an implicit call of the first). Joining adjacent literals uses
the segment marker `-` touching the closing quote:

```koskari
"Hello, "-
f"{name}!"      ; one joined string
```

Format-string slots take expressions; there are no `!r` / `!s`
conversion suffixes -- call `(repr x)` or `(str x)` in the slot.

## Calls on results, attributes, and refs

Dotted attribute access hangs off any expression, not only a name:
`path.stem`, `(rows.sort key: fn)`, and equally a parenthesized
result -- the dot suffix attaches to the closing paren. This is the
preferred spelling for calling a method on the result of a call:

```koskari
((Path root).joinpath "docs")   ; preferred: dot suffix on the result
(.joinpath (Path root) "docs")  ; valid, but stylistically outdated
```

Both compile the same way; write the dot-suffix form.

Chaining two method calls needs a paren around each call step, not
around the whole chain. A dot with no enclosing parens is always an
*attribute read*, never a call -- `x.strip.lower` reads as
`(attr (attr x strip) lower)`: an attribute lookup on the unbound
`strip` method object, calling nothing. Parenthesize each call and let
the next dot suffix onto that call's *result*:

```koskari
((x.strip).lower)   ; correct: call strip, then call lower on its result
(x.strip.lower)     ; WRONG: attribute access only, strip is never called
```

## Subscripts use the bracket suffix

Item access is a bracket suffix on the value, as in Python:
`row["name"]`, `grid[y][x]`, `(line.split)[0]`. The suffix attaches
with no space and chains freely with the dot suffix. Every subscript
takes it: a literal key, a computed key, several keys, and a subscript
that is stored to, deleted or updated in place.

```koskari
config["port"]                  ; a literal key
tbl[(compute-key)]              ; a computed key
xs[(- (len xs) 1)]
grid[row column]                ; several keys are one tuple key
(line.split)[0]                 ; on the result of a call
rows[0].name                    ; chained with a dot suffix
(set! counts[word] (+ 1 n))     ; a store target
(del! cache[key])
(inplace + counts[word] 1)
```

Two other forms reach the same item, and neither is how a subscript is
written:

```koskari
(item config "port")            ; WRONG: the form the suffix reads as
(config.__getitem__ "port")     ; WRONG: the Python method called by name
config["port"]                  ; correct
```

Both run. `(item OBJ KEY)` is what the reader makes of the suffix, and
a macro template is where it is written out. A dunder method is never
called by name where a form reaches it: `(d.__setitem__ k v)` is
`(set! d[k] v)`, and `(d.__delitem__ k)` is `(del! d[k])`.

Keep subscripts out of f-string slots: compute
`var port config["port"]` first and interpolate `{port}`.

Rest parameters in formals are `*:` and `**:` --
`def f [a *: rest **: kwargs]:`. Iteration binds a variable
directly: `for-each [x items]:` takes a `[var seq]` binding, not a
lambda. `&name` yields the reference cell for `name`; a plain `name`
is its value.

---

Full normative rules: [Grammar](../reference/grammar.md) and
[Reader and layout syntax](../reference/reader-layout.md). Reader
failures raise `ReaderSyntaxError`, `ReaderEOF`, or `LayoutError`; see
the [Error guide](../reference/error-codes.md).
