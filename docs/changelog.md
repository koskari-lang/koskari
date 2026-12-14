# Changelog

User-visible changes: language behavior, the command line, tooling, and
documentation. Each release entry says what changed for a reader first
and links to the page that covers it.

## 0.3.0

In development. Published as weekly `0.3.0.devYYYYMMDD` snapshots.

Two changes to control flow alter what existing programs do: `shift`
aborts to its prompt before its handler runs, and a `yield` leaves the
dynamic extents open around it.

- `shift` aborts first. The body's extents between the `shift` and its
  `reset` are left, their leaving actions run, and the handler then
  runs at the `reset`; calling the continuation enters them again.
  `reset-at` and `shift-at` name a prompt by tag, and `abort` leaves
  one without capturing. See [shift](reference/specials/compile-shift.md)
  and [reset](reference/specials/compile-reset.md).
- A `yield` inside a `dyn-wind` or `dyn-with` leaves the extent before
  the consumer has the value, and the step that resumes the generator
  enters it again; a `parameterize` binding is taken out and put back
  the same way. A plain `with`, a `try` and a `finally` run nothing at
  a `yield`. See
  [Dynamic extents in generators](guide/dynamic-extents.md#dynamic-extents-in-generators).
- `iter-next`, `iter-send`, `iter-throw` and `iter-close` join `iter`
  as the iteration protocol, each working on any iterator: a Koskari
  generator, a transform, and Python's sync and async iterators. `next`
  is now another name for `iter-next`. See
  [Iteration verbs](reference/specials/object-operators/index.md#iteration-verbs).
- An iterator that answers both the sync and the async protocol is
  stepped through its async methods by `iter`, the iteration verbs,
  `for-each` and `yield-from`, and through its sync methods on the
  demand path. `next`
  took the sync method of such an object before. A class written in
  Koskari chooses by the methods it defines: `__next__` never
  suspends, while `__anext__` may. See
  [Iterators written as classes](guide/demand-async-and-defer.md#iterators-written-as-classes).
- Unpacking, a `*:` argument, a `*:` segment of a list literal, `,@`
  and `apply` take the elements of a generator, or of a class written
  in Koskari, one at a time where they are written. A step that awaits
  suspends the caller, where it raised `KoskariSyncViolation` before,
  and an async iterator is accepted. An error raised while a `*:`
  argument is iterated is raised as itself; "argument after *: must be
  an iterable" is kept for an operand that is not iterable. See
  [Iterators written as classes](guide/demand-async-and-defer.md#iterators-written-as-classes).
- `demand` applied to a generator function, as `@demand`,
  `(demand FUNC)`, `demand-call` or `demand-apply`, makes a demand
  generator: every step runs on the demand path, whoever steps it, and
  Python takes it with `for` and `next` and not with `async for`. The
  call returned an ordinary async generator before. An `__iter__`
  written as a generator makes one; an `__aiter__` written as a
  generator is the form whose body may await. Applied to any other
  function `demand` is unchanged, and a generator made during such a
  call is an ordinary one. See
  [demand and generators](guide/demand-async-and-defer.md#demand-and-generators).
- A list literal builds a list of its own each time a continuation
  captured inside it is applied; two applications shared one list
  before. `(#list-append LIST-EXPR VALUE)` on a list expression now
  has the value `None`, as it has on a variable, where it was the
  list. See
  [Collection builders](reference/specials/object-operators/index.md#collection-builders).
- `map`, `filter`, `zip` and the `koskari.itertools` transforms ask a
  source for its iterator when they are built, except a source whose
  class writes `__iter__` or `__aiter__` in Koskari: that method is
  called at the transform's first step, where the step is made, and
  sees that caller's dynamic bindings. See
  [map and filter](reference/runtime/map-and-filter.md#sources).
- `send`, `throw` and `close` called from Koskari on a
  step of an async generator (`__anext__`, `asend`, `athrow`, `aclose`)
  take the whole step where they are written. An await inside the
  generator suspends the caller, where `send` returned what the
  generator awaited before. See
  [await](reference/specials/compile-await.md).
- A coroutine, a `defer` and a step of an async generator are
  awaitables and not iterators. `next`,
  `iter`, `for-each` and unpacking raise `TypeError` for one, where
  `next` stepped it and a `for-each` over a coroutine ran no iterations
  before. From Python, `__await__` returns a separate iterator, as
  Python's own coroutines do, and `next(coroutine)` raises `TypeError`.
  A step no longer has a `__next__`; take it with `await` or `send`.
  See [await](reference/specials/compile-await.md).
- Closing a generator at a `yield-from` closes its delegate first, and
  a delegate cleanup that awaits completes within the close.
  `yield-from` takes an operand that has `__aiter__` alone, and a value
  sent into the generator reaches the `send` of a delegate that is not
  a generator. See
  [yield-from](reference/specials/compile-yield-from.md).
- A `coroutine-fn` function takes the required parameters of the
  function it wraps, so a call from Python that leaves one out raises
  `TypeError` when it is made instead of when it is awaited. See
  [`coroutine-fn`](reference/runtime/functions.md#async).
- `@call-with` and `@call-parameterize` over a coroutine function
  deliver a plain function, where they delivered a second coroutine
  function before. Write `@coroutine-fn` on the top line of the stack.
  See [Decorators](guide/decorators.md).
- `inspect.signature` of a `partial` reports the parameters a call can
  still supply, as it does for `functools.partial`.

## 0.2.0

Published as weekly `0.2.0.devYYYYMMDD` snapshots; no final 0.2.0 was
released.

The binding forms are realigned. Source written for 0.1.0 needs
migrating. Most old spellings raise errors; two change meaning, because
both shapes are valid under the new forms: `(define [x] value)` is now a
function `x` of no formals returning the value, where 0.1.0 bound `x` to
the value, and `(class NAME SUPERS body ...)` as an expression now binds
**NAME** and evaluates to None, where 0.1.0 built the class as a value.

- `var` binds a value and `def` a function, in the scope the form
  appears in; `var` over a bracket pattern unpacks. See
  [var](reference/specials/compile-var.md) and
  [def](reference/macros/compile-def.md).
- `class` defines and binds a class; `build-class` builds one without
  binding it. `define-class` and `define-dataclass` are removed: write
  `@dataclass` above `class`. See
  [class](reference/macros/compile-class.md).
- `global` is a prefix over `var`, `def`, `class` and `syntax` that
  binds the form at the module; `global var x` is the idiomatic
  spelling of `define-global x`, which remains as the primitive. In
  block form the word after `global` decides how the block reads, so
  `global class NAME:` may omit the superclass list. `local` is
  removed. See [global](reference/macros/compile-global.md).
- `lazy` is a prefix over `import` and `import-from` that binds the
  names at once and runs the import the first time one of them is
  read. See [lazy](reference/macros/compile-lazy.md).
- `define` takes Scheme's shape, `(define [f x] body...)` for a
  function and `(define x value)` for a value; the old
  `(define f [x] body...)` no longer matches. A return type bundles
  with the name as a typed formal does, `(define [(f :: int) x]
  body...)`; the inline `[f :: int x]` of 0.1.0 is rejected. See
  [define](reference/specials/compile-define.md) and
  [Bindings and refs](guide/bindings-and-refs.md).
- `syntax` defines a transformer, scoped to the rest of a body when
  written inside one. `extend-syntax` extends the module's transformer
  from inside a body too, with the new arms present once the form has
  run. See [extend-syntax](reference/macros/compile-extend-syntax.md).
- A decorator line over a declaration, `var x` with no value, is a
  compile error; a typed value, `var x :: int 0`, is decorated with its
  annotation kept. See [decorate](reference/macros/compile-decorate.md).
- `define-demanding` and `define-coroutine` are removed: write
  `@demand` or `@coroutine-fn` above `def`.
- The `import-from` block layout is removed. A long member list wraps
  in the parenthesised form, with the continuation lines indented
  inside the parens; an `import-from M:` block now reads through the
  default block layout and does not import. See
  [import-from](reference/specials/import-from.md).
- `(vars)` with no operand is the current namespace and replaces
  `(locals)`; `koskari-vars` is its runtime counterpart, and namespaces
  print their members. See [vars](reference/specials/compile-vars.md)
  and [koskari-vars](reference/runtime/koskari-vars.md).

- Builds can leave out read-only code: `KOS_NO_PROTECT=1` at build time
  opts out, and Emscripten builds always do. `compiler/pack-module` then
  defaults to off, turning either sealing pragma on raises `ValueError`,
  and `koskari.lib.build_flags` reports the build. See
  [Builds without read-only code](guide/runtime-tuning.md#builds-without-read-only-code).
- Snapshots carry an experimental Pyodide wheel for running Koskari in a
  browser. See [Supported platforms](project/platforms.md).

## 0.1.0

Published as weekly `0.1.0.devYYYYMMDD` snapshots; no final 0.1.0 was
released.

- S-expressions and an indentation layout that reads to the same forms:
  a line with more than one element is a call, and a line ending in a
  colon opens a block.
- A stackless bytecode evaluator with tail calls, generators, delimited
  and full continuations, dynamic wind, and ambient await.
- Special forms, bootstrap macros, `define-syntax` with template and
  procedural transformers, and hygiene.
- Python interoperability in both directions: `.ki` modules import
  through the standard import system, and every value is a Python
  object.
- Runtime `match` patterns, by-reference parameters, decorators with
  graft and call-time forms, fenced foreign literals, and module
  pragmas.
- The `koskari` command, `.kio` compilation, a language server, and
  editor support for Emacs, Helix, and TextMate.
- Documentation: a quickstart, the Little Koskari and From Python
  tutorials, the guide, and the reference.
