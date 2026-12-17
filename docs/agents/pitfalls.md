# Koskari pitfalls for agents with Python or Scheme priors

Common mistakes and gotchas: Koskari code that parses fine but means
the wrong thing, usually because a Python or Scheme habit was carried
over. For rules about source that fails to *parse* as
intended, see [Writing Koskari source files](writing-ki-files.md).

---

## Coming from Python

**`isinstance` is not the name.** Type tests are `instance?` and
`subclass?`:

```koskari
(instance? x str)       ; not (isinstance x str)
```

**Dashes are not folded to underscores on Python attributes.** Python
names are used verbatim: `(asyncio.get_running_loop)`, not
`get-running-loop`. Koskari-defined names keep their dashes -- except
a name a Python caller must import or access by exact identifier
(`from mod import name`, a module attribute read from Python). Python
identifiers cannot contain `-`; any Koskari name crossing that
boundary by name has to be underscore-cased, dashes reserved for names
that stay Koskari-internal.

**Any direct call from Python needs `demand`, not only callback
arguments.** Koskari runs ambiently async. This applies to every call
made from plain Python code, not only a lambda handed to a Python
higher-order function -- calling a plain `def` top-level function
directly from Python (`mod.some_fn(x)`, no `await`, no event loop)
returns an un-awaited `koskari.lib.Coroutine`, not the value, exactly
like the callback case:

```koskari
(list (py-map (demand {(* %1 %1)}) numbers))   ; python HOF callback
```

The wrap is for PYTHON higher-order functions. The bootstrap `map`,
`filter`, and `partial` are koskari-native types that take koskari
callables directly -- `(list (map {(* %1 %1)} numbers))`, no wrap; see
[Native builtins](native-builtins.md).

```koskari
@demand
def some_fn [x]:                            ; direct-call entry point
  (+ x 1)
```

The s-expression form is `(decorate [demand] (def some_fn [x] (+ x 1)))`.
`@demand` above `def` wraps the function so a synchronous Python caller
with no event loop gets the resolved value. Any top-level function
meant to be imported and called directly by Python (a module boundary a
Python package will call into, a test harness) needs it. A function
called only from other Koskari code does not -- ambient async resolves
those calls without help, and wrapping them anyway is harmless but
unnecessary.

**`@demand` does not make a returned iterator synchronous.** It runs
the call on the demand path and returns what the function returns. A
`map`, or a generator made by another function, comes back unchanged
and still follows whoever steps it. `@demand-iter` converts it into a
sync iterator Python can step:

```koskari
@demand
def doubles [xs]:                 ; returns an ordinary map
  (map (lambda [x] (* x 2)) xs)

@demand-iter
def sync-doubles [xs]:            ; returns a demand iterator
  (map (lambda [x] (* x 2)) xs)
```

The one case `@demand` does cover is a generator function, a `def`
with `yield` in its own body: that returns a demand generator.
`(demand-iter VALUE)` converts an iterator already in hand; called on
a function without `decorate: True` it raises `TypeError`, since a
function is not iterable.

**`list`, `tuple`, `set` and `sum` are Python's.** They step their
argument on the demand path whatever it is, so a step that must wait
raises `KoskariSyncViolation`. `sorted` collects the same way. To
collect from an iterator that waits, step it from Koskari: `for-each`,
or a splice such as `#[*: (map slow xs)]`.

There is no `define-demanding` macro. The name is unbound, so
`(define-demanding some_fn [x] ...)` compiles as an ordinary call and
fails at run time with a `NameError` for `some_fn`. There is no
`define-coroutine` either; use `@coroutine-fn` above `def`.

**`@coroutine-fn` goes on the top line of a decorator stack, once.** It
marks where Python calls in. `@call-with` or `@call-parameterize`
written above it delivers a plain function, which
`inspect.iscoroutinefunction` rejects.

```koskari
@coroutine-fn                               ; right: topmost
@call-with [lock]
def handle [msg]:
  ...

@call-with [lock]                           ; WRONG: handle is a plain
@coroutine-fn                               ; function, not a coroutine
def handle [msg]:                           ; function
  ...
```

`sorted` is a known exception: Koskari's `sorted` demand-wraps a
callable `key:` itself, so no wrap is needed there. The exception does
not extend to `list.sort`, `min`, `max`, or any other python
higher-order function; a bare lambda there yields coroutine keys and
`TypeError: '<' not supported between instances of Coroutine`. For an
item or attribute key, skip the lambda: `itemgetter` and `attrgetter`
build plain python callables.

```koskari
(rows.sort key: (itemgetter "k"))          ; idiom
(rows.sort key: (demand {(item %1 "k")}))  ; also correct
(rows.sort key: {(item %1 "k")})           ; WRONG: coroutine keys
(sorted rows key: {(item %1 "k")})         ; fine: sorted wraps
```

**Builtins that share a stdlib name need no import.** These names
are bound in every module by the bootstrap; importing them is a
python reflex, harmless but never needed:

- from `operator`: `itemgetter`, `attrgetter`
- the natives `map`, `filter`, `zip`, `partial`, `demand`, `next`,
  `iter` (see [Native builtins](native-builtins.md))
- koskari's own `print`, `repr` and `sorted`, in place of python's
- python builtins: `abs`, `chr`, `dir`, `enumerate`, `format`,
  `getattr`, `hash`, `id`, `input`, `len`, `max`, `min`,
  `open`, `ord`, `reversed`, `round`, `setattr`, `sum`, `super`,
  `vars`
- predicates with the `?` suffix in place of the python name:
  `instance?`, `subclass?`, `callable?`, `hasattr?`, `all?`, `any?`,
  `None?`, `nil?`

Anything else from the standard library (`json`, `re`, `subprocess`,
`os.path`, `functools.reduce`, ...) is imported as in python, with
`import` or `import-from`.

**Comprehensions are the `-each` family, and a whole-body `when` or
`unless` is the filter.** `list-each`, `dict-each`, and `each` (the
generator) take a `[var seq]` binding like `for-each`. A body that is
a single `when` or `unless` form collects inside the conditional, so
skipped elements leave no `None` gaps; `dict-each` takes the filter as
a `when:`/`unless:` clause before `key:`/`value:`. The filter does not
compose: a nested `when` is an ordinary expression whose `None` goes
in the result, so write one composite condition.

```koskari
(list-each [x seq] (unless (None? x) x))                  ; filter
(dict-each [w words] when: (& (len w) 1) key: w value: (len w))
(list-each [x seq] (when a (when b x)))                    ; WRONG: None gaps
```

**Call methods on the binding.** When a dict (or any object) is bound
to a name, call its method directly rather than routing through the
type:

```koskari
(config.get "port" 8080)      ; not (dict.get config "port" 8080)
```

**Dict-literal keys are expressions.** A keyword-looking key lowers to
a *name*, not a string: `#{ok: True}` evaluates the name `ok` as the
key and raises `NameError` unless a binding `ok` exists. Quote string
keys:

```koskari
#{"ok": True}
```

## Coming from Scheme or another Lisp

**Write Koskari forms, not Scheme stand-ins.** There is no `eq` /
`eqv?`; equality is `==` (also spelled `equal?`). Rest parameters are
`*:` / `**:`, not a dotted tail. `for-each` takes a `[var seq]`
binding, not a procedure argument.

**`define` takes Scheme's shape.** A function is
`(define [f x] body)` or `(define (f x) body)`, the name inside the
pair with its formals; `(define x v)` binds a value. The shorthand
`(define f [x] body)` matches no rule and raises `SyntaxMatchError`;
a return type bundles with the name, `(define [(f :: int) x] body)`,
as a typed formal does. A pair after `define` is never a pattern:
`(define [a b] x)` defines a function `a` with formal `b`, so unpack
with `(var [a b] x)` or `(define-values [a b] x)`. Idiomatic Koskari
binds functions with `def` and values with `var`; see
[compile/define](../reference/specials/compile-define.md).

**`dyn-wind` takes bodies, not thunks.** Scheme's `dynamic-wind` is
called with three procedures; `(dyn-wind BEFORE BODY AFTER)` is a
special form over three expressions. A `lambda` or a function name in
a segment's place is evaluated and never called: no error is raised
and nothing runs on entry or exit. Write the work itself,
`(dyn-wind (setup) (work) (teardown))`, or the keyword form
`(dyn-wind (before: ...) (body: ...) (after: ...))` for segments of
more than one expression; see
[compile/dyn-wind](../reference/specials/compile-dyn-wind.md).

**Brackets are not vectors.** `[ ]` and `( )` read identically and
compare equal; `[ ]` is a readability convention, covered in
[Brackets and the call convention](../guide/brackets-and-call-convention.md).

**Syntax works in operator position.** The head of a call may itself
be a form headed by a macro; the compiler expands the head and
re-dispatches the whole call, so `((make-op x) a b)` is legal when
`make-op` expands to an operator. A head that is no syntax -- a plain
function call, an attr form -- is left untouched and compiles as an
ordinary call of its value, so method calls like `("-".join items)`
keep their fused spelling. A syntax that has *only* a bare form acts
as an alias in operator position: the head expands and the arguments
ride along. Details in
[Name resolution](../guide/name-resolution-and-prefixes.md).

**The idiomatic form is the direct one.** Koskari prefers `(when x
...)` over `(if x ... None)`, `(unless x ...)` over `(when (not x)
...)`, and direct forms over compositions of primitives; see
[Idiomatic Koskari](../guide/idiomatic-koskari.md).

---

Every pitfall family here is also covered by verified wrong-usage
records: call `search_examples` with `polarity: "invalid"` and the
form's name to get the documented mistake, why it fails, and the
corrected source. See [Querying the corpus](querying-the-corpus.md).
