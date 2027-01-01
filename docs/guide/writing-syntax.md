# Writing syntax for other modules

A macro defined in one module and used in another writes code into a
module it has never seen. Three rules decide what each name in that
code means, and they are the whole contract between the author of a
macro and its users:

1. A name a template binds belongs to that expansion.
2. A name a template reads without binding it means what it means in
   the module that defined the macro.
3. A name a template writes raw, as `-'name`, or builds while it
   expands, means what it means where the macro is used.

[Hygiene](hygiene.md) explains how the expander and the compiler keep
them. This page is about what to write.

## A template names its own module

A template may name anything its module binds: a function, a class, a
variable, an imported name, another macro. The module using the macro
imports none of them.

```koskari
;; units.ki
(var factors #{"km": 1000 "m": 1})

(def to-metres [amount unit]
  (* amount (item factors unit)))

(syntax metres
  (syntax-rules []
    [(metres amount unit) (to-metres amount (str 'unit))]))

(syntax checked
  (syntax-rules []
    [(checked e)
     (let [[v e]]
       (if (< v 0) (raise (ValueError "negative")) v))]))

(syntax distance
  (syntax-rules []
    [(distance amount unit) (checked (metres amount unit))]))

(declare-exports [distance])
```

`distance` expands to `checked` and `metres`, which expand to
`to-metres`, which reads `factors`. A module that uses `distance`
imports that one name:

```koskari
(use units distance)

(def to-metres [amount unit] "mine")
(def run [checked] (distance 3 km))

(run "a local")
;; => 3000
```

The using module's own `to-metres`, and the parameter named `checked`,
are untouched and have no effect on the expansion.

Export the forms a user writes. Nothing needs exporting for a
template's sake, so a helper macro such as `checked` stays internal to
the module, as a private function does.

A template's free names resolve when the expanded code runs, in any
order of definition. `to-metres` may be defined below the macros that
name it.

## A name the caller shares

Some names are meant to be the caller's: a variable the macro defines
for the caller to read, a slot two macros cooperate through, a name
such as `__name__` that must be the using module's. Write those raw,
with `-'name`:

```koskari
;; units.ki
(syntax track
  (syntax-rules []
    [(track amount unit)
     (begin
       (var -'total)
       (set! -'total
             (+ (if &-'total -'total 0) (metres amount unit))))]))
```

```koskari
(use units track)

(track 2 km)
(track 5 m)
total
;; => 2005
```

`total` is the using module's variable. `metres` is still the macro
module's. Without the `-'`, `total` would be a name private to each
expansion, and the two uses would not see each other's.

A raw name is as exposed as any name the caller writes: a local of the
caller's with that spelling is the one the expansion reads. Use it for
names that are part of the macro's documented surface.

## A name built during expansion

A procedural macro that builds a symbol and emits it inside `datum`
produces a name with no template behind it. It resolves where the
macro is used. That is the basis of dispatch by name, where the forms a
macro delegates to are found among whatever the user has in scope:

```koskari
;; units.ki
(syntax shape
  (macro-rules []
    [(shape kind rest ...)
     `(,(datum (symbol f"shape/{kind.datum.base}")) ,@rest)]))

(syntax shape/square
  (syntax-rules [] [(shape/square side) (* side side)]))

(declare-exports [shape shape/square])
```

```koskari
(use units shape shape/square)

(syntax shape/circle
  (syntax-rules [] [(shape/circle r) (* 3 r r)]))

#((shape square 4) (shape circle 2))
;; => #(16 12)
```

The user brings a kind into scope by importing its name, and adds one
by defining it. The library enumerates nothing. A kind that is not in
scope is an ordinary unbound name: `(shape hexagon 1)` raises
`NameError` for `shape/hexagon` when it runs. A dispatcher that should
refuse an unknown kind at compile time is written as a `special-rules`
form, which is handed the compiler and can ask it whether the name is
bound.

## Extension points

[`extend-syntax`](../reference/macros/compile-extend-syntax.md) adds
rules to a macro and binds the extended macro in the module that
extends it. The original, in its own module, is unchanged. A template
that names the macro plainly therefore reaches the original, by rule 2,
and never sees a user's extension. A template that means "whichever
version the user has" writes the head raw:

```koskari
;; render.ki
(syntax show-one
  (syntax-rules []
    [(show-one x) (str x)]))

(syntax show
  (syntax-rules []
    [(show x ...) #[(-'show-one x) ...]]))

(declare-exports [show show-one])
```

```koskari
(use render show show-one)

(extend-syntax show-one
  (syntax-rules [loud]
    [(show-one (loud x)) (.upper (str x))]))

(show "a" (loud "b"))
;; => #["a" "B"]
```

With `(show-one x)` written plainly in the `show` template, the result
would be the original rule applied to `(loud "b")`.

An extension point reached this way belongs to the using module, so
the user must import it, and two libraries that each extend the same
macro cannot both be in scope under its name.

## State and scope

A template resolves in its module and nowhere narrower. It does not
close over a `let` or a function around its definition. Give expanded
code access to a scope by putting the scope around a function and
having the template call the function. The body of a `macro-rules` or
`macro-match` rule is itself a function and does close over the scope,
for state the macro uses while it expands. Both are shown under
[A macro defined inside a scope](hygiene.md#a-macro-defined-inside-a-scope).

## What a user of a macro can rely on

- Import the forms you write, and the names a dispatching macro is
  documented to look up. Nothing else.
- Your own names do not reach into an expansion. A local or a module
  binding that happens to share a name with one of the macro's helpers
  changes nothing.
- The macro's bindings do not reach out. A temporary a template binds
  is invisible to the code you pass in.
- Defining a macro under the name of a core form, such as `when`,
  changes the code you write in that module. A macro from another
  module, a core one included, still expands to the form its own module
  has.
- A compiled module holds its macro uses already expanded. It is
  rebuilt when its own source changes, not when a module whose macros
  it used changes, so rebuild a module's users after changing a macro.

## When a template names something its module lacks

A template name the macro's module does not bind is an error when the
expanded code reads it:

```
NameError: Empty reference: render.missing-helper
```

The message names the macro's module and the name it lacks, and is
addressed to the macro's author. Either the module is
missing a definition or an import, or the name was meant to be the
caller's and wants `-'`.

## Limits

- [`let-syntax`](../reference/macros/compile-let-syntax.md) makes a
  rewriting rule for one form, not a macro of the module. The names
  its template uses but does not bind are read where the rule is
  used, so a binding of the same name inside that form is the one the
  template reads. A name the template binds is still private to the
  expansion. A `syntax` form inside a body is a macro of the module,
  bound when the body runs.
- A template in one module that defines a macro for use in another
  loses the bindings of the expansion that wrote it; the inner template
  resolves in the outer macro's module. A binding the defined macro is
  meant to share is written raw at the binder and in the inner
  template, or named by the caller. See
  [Data and source](hygiene.md#data-and-source).
- A name that both modules bind, `__name__` or `__file__`, is the
  macro module's in a template. Write `-'__name__` for the user's.

## See also

- [Macros and hygiene](macros-and-hygiene.md): defining a macro,
  templates and procedures
- [Hygiene](hygiene.md): the mechanism behind the three rules
- [Name resolution and prefixes](name-resolution-and-prefixes.md): how
  a head resolves to a macro
- [`use`](../reference/specials/use.md): importing a macro with its
  facets
- [`datumq`](../reference/macros/compile-datumq.md) and
  [`datum`](../reference/macros/compile-datum.md)
