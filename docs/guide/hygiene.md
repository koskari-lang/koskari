# Hygiene

A macro writes code on the caller's behalf. Hygiene is the rule that the
names the macro writes and the names the caller writes stay apart:

1. A name a template binds belongs to that expansion. It never captures
   a caller's name.
2. A name a template reads without binding it means what it means in
   the module that defined the macro, whatever the caller has bound
   under that name.
3. A name a template writes raw, as `-'name`, means what it means where
   the macro is used.

Koskari keeps them apart by turning every symbol a template introduces
into a `gensym`, a symbol that remembers which expansion wrote it and
which module that expansion's macro was defined in. The compiler
resolves such a symbol against what that expansion bound, and then in
that module.

## The problem hygiene solves

Take a `swap!` macro that needs a temporary:

```koskari
syntax swap!:
  syntax-rules []:
    swap! a b:
      let [[tmp a]]:
        set! a b
        set! b tmp
```

Without hygiene, `(swap! tmp other)` expands to
`(let [[tmp tmp]] (set! tmp other) (set! other tmp))`, and the caller's
`tmp` is shadowed by the template's before it is read. That is capture:
the template's binder swallows the caller's name. Hygiene keeps the two
`tmp`s apart:

```koskari
var tmp 1
var other 2
(swap! tmp other)
;; tmp is 2, other is 1
```

A name the template uses but does not bind is free. It resolves in the
module that defined the macro, as a name in a function body resolves in
the module that defined the function:

```koskari
syntax twice:
  syntax-rules []:
    twice v:
      (double v)

def double [x] (* x 2)
(twice 4)
;; => 8
```

A caller's own `double` does not get in the way, as a local or as a
module binding of the module that uses the macro:

```koskari
def quadruple [double]:
  (twice double)

(quadruple 4)
;; => 8
```

The template's `double` is the function above; the `double` the caller
passed in is the parameter. A module that imports `twice` does not need
to import `double`, and the macro's module does not need to export it.
The name may be defined after the macro, or after the macro's first
use: it is looked up when the expanded code runs. A name the macro's
module never binds raises `NameError` there, naming that module.

## How Koskari achieves it

Each expansion of a macro draws a fresh mark, an integer no other
expansion in the process has drawn. As the expander transcribes the
template, every symbol the template itself wrote becomes a gensym: a
symbol whose spelling is the written name followed by `#` and the mark
in hex, `tmp#b23376a7`, and which remembers both parts. Material the
caller supplied, the pieces the pattern captured, is spliced in as it was
written and is never marked.

A gensym is a symbol. `symbol?` answers true for it and it sits in a
pair like any symbol. It is not interned: each is its own object,
different from the plain `tmp` and from the plain symbol that shares
its spelling. Equality is identity, so nothing that compares symbols
confuses them. Here the mark is chosen so the spelling is fixed; a
template's mark comes from the process counter.

```koskari
>>> var g (gensym (symbol "tmp") marks: #(26))
>>> (str g)
"tmp#1a"
>>> g.base
tmp
>>> g.marks
#(26)
>>> (== g g.base)
False
>>> (is (symbol (str g)) g)
False
```

`base` is the symbol the template wrote. Every plain symbol and keyword
has a `base` as well, which is itself, so code that wants the written
spelling of an atom reads `.base` with no test for what kind of atom it
has.

A keyword a template writes is scoped with its symbols, and prints as
the plain keyword. Where a keyword is a label, at a call site, as a
`cond` clause tag, or as a value, the compiler reads the plain keyword.
In a formals list it names a parameter: callers pass it by the plain
name, and the body's mention of it is the template's own variable.

## What the expander does

A `syntax-rules` or `syntax-match` arm transcribes its template. Each
symbol that appears in the template and is not a pattern variable is
scoped with the expansion's mark; each pattern variable is replaced by
what it captured, unmarked. `macroexpand-1` shows the result by its
written names, since a printed form is source and the marks are not:

```koskari
>>> (macroexpand-1 '(swap! x y))
(let [[tmp x]] (set! x y) (set! y tmp))
```

The `tmp` in that output is a gensym; `x` and `y` are the caller's
symbols. `str` of the gensym itself shows the mark.

A `macro-rules` or `macro-match` arm is a procedure that builds its
output by hand, with quasiquote or `cons`. The expander scopes that
output after the handler returns: every symbol outside a captured piece
gets the expansion's mark, and a piece the caller supplied, which arrives
inside a `datum` box, is left alone. For a hand-written macro a
quasiquoted template therefore behaves like a `syntax-rules` one:

```koskari
syntax with-tmp:
  macro-rules []:
    with-tmp expr:
      `(let [[tmp 10]] (+ tmp ,expr))

var tmp 1
(with-tmp tmp)
;; => 11: the template's tmp is 10, the caller's tmp is 1
```

A procedural macro may also call `gensym` for a name it wants fresh in
its own right. `(gensym "t")` returns a gensym with a mark of its own,
distinct from every other gensym and from the plain `t`. It is a symbol
and goes into the output like one:

```koskari
syntax with-fresh:
  macro-rules []:
    with-fresh expr:
      var t (gensym "t")
      `(let [[,t 10]] (+ ,t ,expr))

(with-fresh tmp)
;; => 11
>>> (macroexpand-1 '(with-fresh tmp))
(let [[t 10]] (+ t tmp))
```

A backtick is data, so it projects any marks a symbol in the handler's
body already carries. A macro that a template defines needs the marks
kept; see [Data and source](#data-and-source).

## Data and source

A quoted form is data. `'(tmp)` in a template yields `(tmp)` holding the
plain symbol `tmp`, the same object as `'tmp` written by hand, and a
backtick does the same for its literal parts. So `(== kind 'ok)` in a
template is true for a caller's `'ok`, and a `case` literal a template
writes matches a plain symbol. The marks are the compiler's, for binding
and resolving; a value the program compares does not carry them.

One kind of macro wants the opposite: a macro that defines another
macro. The inner macro's patterns and templates are source the expander
will read back later, and the inner template must reach the binder the
outer expansion made:

```koskari
(syntax mk-getter
  (syntax-rules []
    [(mk-getter name val)
     (begin
       (var secret val)
       (global syntax name (syntax-rules [] [(name) secret])))]))

(var secret 100)
(mk-getter get-secret 7)
(get-secret)
;; => 7
```

The outer expansion writes `secret#outer` at both the `var` and the
inner template. When the inner macro expands, its template symbol gains
the inner mark as well, `secret#outer#inner`, and the compiler's lookup,
below, finds `secret#outer`. This works because `syntax` quotes
patterns and templates with `quote-syntax`, spelled `#'`, which keeps
marks; a plain `quote` would have projected `secret#outer` to `secret`
and the inner template would have found the module's `secret`.

The binder is private to the expansion, under a marked name no other
module can import. `get-secret` reaches it from code compiled in the
module where `mk-getter` was used, where that marked name is declared.
Used from another module, its `secret` is the plain `secret` of the
module that defined `mk-getter`. A macro-defining macro whose macro is
meant for other modules gives the shared binding a real name: it writes
the name raw at the binder and in the inner template, `(var -'secret
val)` and `[(name) -'secret]`, or takes the name from its caller. The
generated macro then reads a plain name of its own module, as any
template does.

A procedural inner macro has to say so itself, because its output is
built by a backtick in a body the compiler cannot tell from any other
code:

```koskari
(syntax mk-getter
  (syntax-rules []
    [(mk-getter name val)
     (begin
       (var secret val)
       (global syntax name (macro-rules [] [(name) #`secret])))]))

(var secret 100)
(mk-getter get-secret 8)
(get-secret)
;; => 8
```

`` #` `` is `quasiquote-syntax`: a backtick that keeps marks. With a plain
backtick, `(get-secret)` is 100: the handler's `secret` was written by the
outer template and carried `#outer`, the backtick treated it as data and
projected it to `secret`, and the inner expansion's `secret#inner` fell
through to the module. The two spellings exist so the author can name
which one they mean; nothing in the surrounding form does it for them.
Data takes `'` and `` ` ``; source handed to a later
expansion takes `#'` and `` #` ``. Outside a template the four are the
same, since hand-written source carries no marks.

## Writing a name the use site shares

A name a template binds is private to its expansion, and a name it
reads is its own module's. A template that means a name at the use site
writes that name raw: a variable of the caller's it assigns, a name the
caller's own form binds, a module-level name such as `__name__` that
must be the using module's, or a name through which macros cooperate,
where one defines it and another reads it. In a `syntax-rules` or
`syntax-match` template, `(datumq name)`, or its reader shorthand
`-'name`, writes `name` as the caller would, unmarked:

```koskari
(syntax set-slot
  (syntax-rules [] [(set-slot v) (var (datumq shared-slot) v)]))
(syntax read-slot
  (syntax-rules [] [(read-slot) (datumq shared-slot)]))

(set-slot 7)
(read-slot)
;; => 7
shared-slot
;; => 7
```

`(datumq X)` takes exactly one form and emits it as written: nothing in
it is marked, and a pattern variable inside it is not substituted.
Errors in the form point at where the template wrote it.

A parameter a template introduces is private to the expansion too: a
caller's form spliced into the body does not see it. Callers still pass
it by its plain name. A template whose parameters the spliced code is
meant to read writes them raw, where it declares them and where it
reads them. A name the template reads
without the directive is the template's own, and does not find a
parameter declared raw:

```koskari
(syntax make-pair-fn
  (syntax-rules [] [(make-pair-fn name) (def name [-'x -'y] #(-'x -'y))]))

(make-pair-fn pair-of)
(pair-of y: 2 x: 1)
;; => #(1 2)
```

The expansion consumes the directive. A template that defines another
macro nests it once per level, `(datumq (datumq slot))` or `-'-'slot`,
so the inner template receives the raw `(datumq slot)` and its own
expansion writes `slot`:

```koskari
(syntax make-setter
  (syntax-rules []
    [(make-setter mname)
     (global syntax mname
       (syntax-rules [] [(mname v) (var (datumq (datumq slot)) v)]))]))

(make-setter set-slot)
(set-slot 11)
slot
;; => 11
```

A template that has to write a `datumq` call itself, as in the body of
a procedural macro it defines, writes the head raw:
`((datumq datumq) name)`. A `datum` call needs no escape; `datum` has no
meaning in a template. In a procedural body, `(datumq name)` is the
ordinary macro and returns the same raw form; inside a backtick it is
data like the rest, so it is unquoted: `` `(var ,(datumq slot) 0) ``.

## A macro defined inside a scope

A template resolves in its module and nowhere narrower. It does not
close over a `let` or a function body around its definition:

```koskari
@let [[x 5]]
syntax five:
  syntax-rules []:
    case (_):
      x
```

`(five)` reads the module's `x`, not the `let`'s, and raises
`NameError` when the module has none. To give expanded code access to
a scope, put the scope around a function and have the template call
it:

```koskari
@let [[x 5]]
def five-value []:
  x

syntax five:
  syntax-rules []:
    case (_):
      (five-value)

(five)
;; => 5
```

The body of a `macro-rules` or `macro-match` rule is a function, and
it does close over the scope. State the macro uses while it expands
works as it would in any function:

```koskari
@let [[count 0]]
syntax next-id:
  macro-rules []:
    case (_):
      (setq count (+ count 1))
      count

#((next-id) (next-id))
;; => #(1 2)
```

The line is between the code a macro runs and the code it emits.

## What the compiler does

The compiler treats a gensym as a symbol with a longer spelling. A
binder written as a gensym, in `var`, `def`, `let`, a lambda's formals,
`labels`, or `letrec`, declares the derived spelling, so the template's
`tmp` lives in the namespace as `tmp#b23376a7` beside the caller's `tmp`.

A reference written as a gensym is resolved when the enclosing function
body or module is complete and every declaration in it is known. The
compiler tries the candidate spellings longest first: the full spelling,
then the spelling with the newest mark removed, down to the spelling
with one mark. The plain name is not a candidate, so a binding at the
use site under the written name is never the one found.
The first candidate that something visible declares wins: the inline
scopes open around the reference, the function body, the bodies that
enclose it, and finally the module. That is why the inner template of a
macro-generating macro reaches the outer expansion's binder:
`secret#outer#inner` is not declared, `secret#outer` is.

Failing all of those, the name is the plain name in the module that
defined the macro. The compiled code holds a reference to that
module's binding, so it reads and assigns the same variable the
macro's own module does, and no local or module binding at the use
site stands in for it. A gensym made by hand with `(gensym)` belongs
to no macro, and resolves as the plain name where it is used.

Declarations in a sibling scope do not count. A template that writes
`(let [[tmp 1]] tmp)` and then `tmp` again outside the `let` resolves
the second `tmp` as a free name: the `tmp` of the macro's module.

A head in call position is looked up in the module that defined the
macro. A macro or special the same expansion defined under a scoped
spelling is found first. Failing that, the head names the macro or
special the defining module sees under the plain name, one it does not
export included, and a macro of the same name at the use site does not
replace it. A head the defining module has no macro for is not a macro
use: the form is a call of that module's binding of the name. Write
the head raw, as `-'name`, to name the use site's macro.

Some positions read a name as a label rather than as a binding, and
there the compiler reads the base:

- an attribute name, in `(attr obj name)` and in `(.method obj ...)`;
- a member name in `import-from`, though the binding it goes into keeps
  the template's marks;
- a keyword at a call site, as a clause tag, or as a value;
- a function parameter's name as callers pass it and as the function's
  signature shows it, though the variable it binds keeps the template's
  marks;
- a parameter name, in `parameterize`, `parameter`, and the forms that
  lower to them, since a parameter is addressed by its spelling;
- the operator in an inplace assignment;
- quoted data, as above.

A name a template binds in a `class` body is the template's own, as
in any other scope, so it is not an attribute a caller can name. A
member the class is meant to expose is written raw:

```koskari
syntax greeter:
  syntax-rules []:
    case (greeter name):
      class name []:
        var -'greeting "hi"

greeter Greeter
Greeter.greeting
;; => "hi"
```

`global` in a template binds the module under the scoped
spelling, so each expansion gets its own global and the caller's
same-named global is untouched:

```koskari
syntax counter:
  syntax-rules []:
    counter:
      begin:
        global var hits 0
        set! hits (+ hits 1)
        hits

var hits "mine"
(counter)
;; => 1
hits
;; => "mine"
```

A formal named by a keyword is scoped like any other parameter, and
callers pass it by the name the template wrote:

```koskari
syntax kw-formal:
  syntax-rules []:
    kw-formal:
      lambda [count: 1]:
        count

var kf (kw-formal)
(kf)
;; => 1
(kf count: 5)
;; => 5
```

The template's `count:` and the `count` in its body carry the same
mark, so they are one variable. A caller-supplied form spliced into
that body that mentions `count` means the caller's own `count`.

## Seeing the marks

Printing hides marks and `str` of a single gensym shows them. To see the
scoped spellings a module ended up with, look at its namespace:

```koskari
(counter)
(counter)
(list (filter (lambda [k] (k.startswith "hits")) (list (globals))))
;; => #["hits" "hits#50e3cb5e" "hits#50e3cb60" "hits#50e3cb62"]
```

Each `(counter)` was its own expansion with its own mark. A `.kio` file
holds compiled code, whose names are plain spellings such as
`hits#50e3cb5e`. A template the file carries, in a macro it defines or a
`#'` form, is stored by its written names, each with the module that
wrote it, and marked afresh when it expands. Marks are drawn from a base chosen at random once per process,
so a scoped spelling compiled into a file is not minted again for a
different name by the process that loads it.

## See also

- [Macros and hygiene](macros-and-hygiene.md): defining macros, templates
  versus procedures, expansion order
- [Writing syntax for other modules](writing-syntax.md): the rules as
  they apply to a macro library and its users
- [compile/quote-syntax](../reference/specials/compile-quote-syntax.md)
  and [compile/quasiquote-syntax](../reference/specials/compile-quasiquote-syntax.md)
- [compile/datum](../reference/macros/compile-datum.md)
- [koskari.hygiene](../reference/api/koskari-hygiene.md): the expander's
  scoping and finalize functions
