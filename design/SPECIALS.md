# Koskari Special Forms — Implemented Reference

This document describes the special forms currently implemented in the Koskari
compiler. It is the reference for use-cases, syntax, and examples when adding or
changing specials. For a broader catalog of planned forms (from python-sibilant
and sibilant-ceval), see [language/special-forms.md](language/special-forms.md).

Specials are registered in the compiler's module namespace; the compiler
dispatches on the head symbol of a list form. The forms below are implemented in
`koskari/compile/specials/` and use helpers from `koskari/compile/helpers.py`
where applicable. Many handlers declare structure with **`koskari.matcher`**
patterns (`@special(..., patterns=...)`); see [MATCHER.md](MATCHER.md) for
matcher syntax, capture shapes, and hygiene behaviour.

## Macros, reader macros, hygiene, and compiler optimizations

**Reader macros** — Parse-time character dispatch is implemented on
`koskari.reader.parser.Parser`: `set_macro_character`, `remove_macro_character`,
and default readers for quote, quasiquote, unquote, and unquote-splicing.

**Compile-time macros** — User-facing **`(define-syntax NAME SPEC)`** is expanded
by the **`compile/define-syntax`** macro in `koskari/bootstrap/_define_syntax.ki` (not a
`@special`). **`SPEC`** must begin with **`syntax-rules`**, **`macro-rules`**,
**`syntax-match`**, **`macro-match`**, **`special-rules`**, or **`special-match`**;
see **`compile/define-syntax`** and the **`compile/syntax-rules`**,
**`compile/macro-rules`**, **`compile/syntax-match`**, **`compile/macro-match`**,
**`compile/special-rules`**, and **`compile/special-match`** sections below.
**RULE** vs **MATCH** pattern languages and the shared transformer model are
documented in
[language/unified-matcher-transformer-model.md](language/unified-matcher-transformer-model.md).
Canonical matcher and hygiene reference:
[MATCHER.md](MATCHER.md).

**Special-form transformers** — **`special-rules`** and **`special-match`** build
**`SpecialTransform`** values (`koskari/syntax.py`): rule procedures are
invoked with **`compiler`**, **`tc`**, and keyword arguments from the match
(unlike **`macro-rules`** / **`macro-match`**, which receive only keyword args).

**Marks and hygiene** — **`koskari.syntax`** and **`koskari.hygiene`** own
template transcription and expansion finalize; macro output runs
**`koskari.layout.apply_layout`** (module namespace), a procedural
arm's output is scoped, and the `Datum` boxes are peeled. A symbol a
template introduced reaches the compiler as a **`gensym`**, a symbol
subtype, and is declared and resolved under its derived spelling; a keyword
is never scoped. A handler that reads a name by hand reads a tag or label
through `.base` and a binder or reference by its spelling. See
[MATCHER.md](MATCHER.md) § Hygiene model for **`gensym`** and § Datum and
DatumFrame for the boxes, and, for the superseded design,
[archive/macro-hygiene-syntax-boxes.md](archive/macro-hygiene-syntax-boxes.md) and
[archive/matcher-hygiene-extensions.md](archive/matcher-hygiene-extensions.md).


## compile/bytecode

**Symbol:** `compile/bytecode`

**Syntax:** `(bytecode [OP ARG] ...)`

**Use-case:** Direct bytecode injection for tests, debugging, or hand-written
code. Each element of the body is a pair (or list) `[OP ARG]` where `OP` is an
opcode name (e.g. `CONST`, `RETURN`) or integer, and `ARG` is the instruction
argument (optional; defaults to 0).

**Behaviour:** Compiles to a single fragment that emits the given instructions in
order. No constant-pool or label resolution is done inside the form; the
compiler's normal `complete` pass handles that. Opcode names are the
`OpCode` members, spelled without the `KOS_OP_` prefix the C enum uses.

**Examples:**

```scheme
;; Return a constant string
(bytecode
  [CONST "Hello World"]
  [RETURN 1])

;; Load two variables and call a function of two arguments
(bytecode
  [VAR add]
  [VAR value_a]
  [VAR value_b]
  [CALL 2]
  [RETURN 1])
```

## compile/begin

**Symbol:** `compile/begin`

**Syntax:** `(begin EXPR ...)`

**Use-case:** Sequential evaluation of expressions; useful for side effects and
for running several forms in order while returning only the last value. Common
building block for blocks and bodies.

**Behaviour:** Compiles each expression in order. All but the last expression are
evaluated and then popped from the stack (their values are discarded). The last
expression's value is left on the stack (and is the value of the begin). Empty
body compiles to pushing `None` and returning it.

**Examples:**

```scheme
;; Single expression: just that value
(begin (call print "hello"))

;; Multiple expressions: run all, value is the last
(begin
  (call do-something)
  (call compute-result))
```

## compile/call

**Symbol:** `compile/call`

**Syntax:** `(call CALLEE ARG ...)`

Argument specifiers (order matters; analogous to Python 3.5+):


| Form        | Syntax     | Example          | Pythonic equivalent |
| ----------- | ---------- | ---------------- | ------------------- |
| Positional  | `EXPR ...` | `(f a b c)`      | `f(a, b, c)`        |
| Keyword     | `KEY: VAL` | `(f x: 1 y: 2)`  | `f(x=1, y=2)`       |
| Star args   | `*: EXPR`  | `(f *: more)`    | `f(*more)`          |
| Star kwargs | `**: EXPR` | `(f **: kwargs)` | `f(**kwargs)`       |


Positionals may interleave with `*:` (star args); keywords may interleave with
`**:` (star kwargs). All positionals and `*:` must come before any keywords or
`**:`; a keyword cannot be followed by `*:` or a positional. Full form examples:

```scheme
(call fn a b *: more x: xval y: yval **: kwargs)
```

is equivalent to `fn(a, b, *more, x=xval, y=yval, **kwargs)` in Python.

```scheme
(call fn a *: bargs c *: dargs)
(call fn x: 1 **: kw1 y: 2 **: kw2)
```

are equivalent to `fn(a, *bargs, c, *dargs)` and
`fn(x=1, **kw1, y=2, **kw2)` in Python.

**Use-case:** Generic function application. Evaluates the callee and each
argument, then emits CALL (positional only), CALL_NAMES (positional + keywords),
or CALL_STAR (any use of `*:` or `**:`).

**Behaviour:** If the callee is `(attr OBJ SYM)` or `(compile/attr OBJ SYM)`,
the form expands to `(compile/call-attr OBJ SYM ARGS...)` and that form is
compiled instead. If the callee is a symbol whose name begins with `.` and
there is at least one argument, the first argument is treated as the receiver
`OBJ` and the remainder as `ARGS...`; the leading dot is stripped from the
callee symbol to obtain `SYM`, and the form expands to
`(compile/call-attr OBJ SYM ARGS...)` the same way.

Otherwise, compiles the first subform (the callee), then parses the remaining
forms with `gather_parameters` into positionals and
star-args (interleaved) and keywords and starstar-args (interleaved).
Positional-only calls emit `CALL n`; keyword calls emit `CALL_NAMES`; any star
or starstar use emits `CALL_STAR`. Tail-call mode (`tc`) is respected when set
by the compiler.

**Examples:**

```scheme
;; Positional
(call + 1 2)
(call my-func a b c)

;; Keyword (KEY: VAL)
(call fn 1 2 name: "x")

;; Star args (*: EXPR) and star kwargs (**: EXPR)
(call apply-fn *: args)
(call merge *: pos **: kw)
(call fn a b *: rest x: 1 **: extra)

;; Interleaved (Python 3.5+ style)
(call fn a *: bargs c *: dargs)
(call fn x: 1 **: kw1 y: 2 **: kw2)

;; Method call via attr expansion: (call (attr obj m) args) → compile/call-attr
(call (attr s upper))
(call (attr obj split sep) "-")

;; Dot-prefix callee: (call .m obj args...) → compile/call-attr (same as attr)
(call .upper s)
(call .split s "-")
```

## compile/call-attr

**Symbol:** `compile/call-attr`

**Syntax:** `(call-attr OBJ SYM [ARG ...])`

**Use-case:** Call a method by name: resolve `obj.sym`, then invoke with the
given arguments. Equivalent to `obj.sym(arg...)` in Python. Supports positional
args, keyword args (`KEY: VAL`), and `*:` / `**:` (emits CALL_ATTR_STAR).

**Behaviour:** Compiles OBJ, then parses ARGS with `gather_parameters`.
Positional-only emits `CALL_ATTR`; positional + keywords emits `CALL_ATTR_NAMES`;
any `*:` or `**:` emits `CALL_ATTR_STAR`. SYM must be a symbol (the attribute
name).

**Note:** `(compile/call (attr obj name) args)` and `(compile/call (compile/attr obj name) args)`
expand to this form before compilation. So does `(compile/call .name obj args...)` when `.name`
is a symbol whose text starts with `.` and at least `obj` is present (the dotted callee is not
used as a variable).

**Examples:**

```scheme
;; Positional only
(call-attr s upper)
(call-attr s split sep)
(call-attr s replace "l" "L")

;; With keywords
(call-attr obj m 99 name: 42)

;; Star args (emits CALL_ATTR_STAR)
(call-attr obj fn *: args **: kwargs)
```

**Tests:** `tests/compile/specials/test_call_attr.py`

## compile/lambda

**Symbol:** `compile/lambda`

**Syntax** (most specific forms first; `NAME` is optional in all groups):


| Shape                        | Form                                               |
| ---------------------------- | -------------------------------------------------- |
| Named + return               | `(lambda NAME :: RET FORMALS BODY ...)`    |
| Named + return (`type:`)     | `(lambda NAME type: RET FORMALS BODY ...)` |
| Anonymous + return           | `(lambda :: RET FORMALS BODY ...)`         |
| Anonymous + return (`type:`) | `(lambda type: RET FORMALS BODY ...)`      |
| Named, no return             | `(lambda NAME FORMALS BODY ...)`           |
| Anonymous, no return         | `(lambda FORMALS BODY ...)`                |


`RET` is a single expression (not a formal parameter). Like parameter
annotations, it is compiled and evaluated in the **defining scope** at
function-creation time and becomes `__annotations__['return']` as a real
object (e.g. `:: int` yields the `int` type). A string literal is the
forward-reference escape hatch: it stays a string, resolved lazily (dotted
lookup against the defining namespace) on first `__annotations__` /
`__signature__` access; failures stay strings and are never retried. See
[archive/function-annotations-opcode.md](archive/function-annotations-opcode.md).

**Formals:** A list or improper list of parameter names, optionally with keyword
parameters and defaults, e.g. `[a b]`, `[a b c: default-c]`, or a single symbol
for rest. Supports `*` and `**` in formals (see `gather_formals` in helpers and
the **FORMALS** composite in [MATCHER.md](MATCHER.md)).
Parameter types may use `::` / `type:` on individual parameters (see formals
helpers).

A positional or keyword parameter may be marked **by-ref** with a leading `&`
(e.g. `[a &result]`). The parser records it in the `by_refs` tuple on the
parsed `Formals`; at application the binder installs the caller-supplied `Ref`
as the slot's storage so `set!` in the callee writes through to the caller. Not
permitted on `*` / `**`. See [SYNTAX.md](SYNTAX.md) (By-ref formals).

**Docstring:** If the first form in `BODY` is a string literal, it is taken as
the function docstring (`discover_docstring` in helpers). It is attached to the
fragment, stored on `Code` as `code.extras['doc']`, and appears on the callable
as `__doc__`. A leading `(compile/begin ...)` in the body is peeled only for
docstring discovery; the body is still compiled in full.

**Use-case:** Create an anonymous or named function value. Named lambdas bind the
given name in the function's scope so the function can refer to itself (e.g. for
recursion in an immediately-invoked named `compile/let` or inline `(compile/lambda NAME ...)`).

**See also:** `compile/function` — named function values **without** a closure
self-binding at `BUILD_FUNCTION` time. Prefer `compile/function` for
`def`, the Scheme `(define (NAME FORMALS ...) ...)` arm, and decorator
wrappers; prefer named `compile/lambda` when the body must call the exact
function object being created (e.g. named `compile/let`).

**Behaviour:** Matches one of the shapes above, parses formals with
`gather_formals`, builds a fragment that declares the parameter names, compiles
the body with `helper_begin`, and completes it as a function. Annotation
expressions (parameter types and `RET`) are compiled in the enclosing scope
and their values pushed first (string literals stay `CONST` forward
references), followed by keyword-default values, also compiled in the
enclosing scope. Pushes a `FunctionSpec` constant and emits `BUILD_FUNCTION`
with the defaults and annotation name tuples in its extra row (see
[OPCODES.md §16](OPCODES.md#kos_op_build_function)).

**Examples:**

```scheme
;; Anonymous identity
(lambda [x] x)

;; Anonymous two-argument function
(lambda [a b] (call + a b))

;; Named lambda for recursion
(lambda fact [n]
  (call fact ...))

;; Keyword parameter with default
(lambda [x flag: true] ...)

;; Return type (named and anonymous)
(lambda f :: int [x] x)
(lambda :: str [x] "hi")

;; Docstring + return type
(lambda g :: int [x] "doc for g" x)
```

**Tests:** `tests/compile/specials/test_lambda.py`

## compile/function

**Symbol:** `compile/function`

**Syntax** (named only; most specific forms first):


| Shape                    | Form                                                  |
| ------------------------ | ----------------------------------------------------- |
| Named + return           | `(function NAME :: RET FORMALS BODY ...)`     |
| Named + return (`type:`) | `(function NAME type: RET FORMALS BODY ...)` |
| Named, no return         | `(function NAME FORMALS BODY ...)`            |


There is no anonymous `compile/function` form; use `compile/lambda` for that.

**Formals, return type, and docstring:** Same rules as `compile/lambda` (see
that section). `RET` is evaluated in the defining scope at function-creation
time and exposed as `__annotations__['return']`. A leading string in `BODY`
becomes `__doc__`.

**Use-case:** Create a **named** function value whose body must **not** receive
a closure self-binding for `NAME` at `BUILD_FUNCTION` time. The name in the
body resolves via outer or module bindings instead — e.g. after decorators wrap
the stored definition, or when `def` or the Scheme `compile/define` / `compile/define-global`
function arm stores the function and recursive calls use that binding.

**Behaviour:** Same pipeline as `compile/lambda` via `helper_function` with
`selfref=False`: `gather_formals`, `helper_begin`, `FunctionSpec`,
`BUILD_FUNCTION`. Does **not** call `declare_var` for `NAME` on the inner
function fragment (contrast named `compile/lambda`).

**Examples:**

```scheme
;; Named function (no inner self-ref for double)
(function double [x] (call * x 2))

;; Return type
(function f :: int [x] x)

;; Docstring + return type
(function g :: int [x] "doc for g" x)
```

**Implementation:** `koskari/compile/specials/lambda_.py`

**Tests:** `tests/compile/specials/test_lambda.py` (shared helper);
`tests/compile/specials/test_define.py` (define / define-global function arm)

## compile/let

**Symbol:** `compile/let`

**Syntax:**

- Unnamed: `(let BINDINGS BODY ...)`
- Named: `(let NAME BINDINGS BODY ...)`

**Bindings:** A list of binding forms; each is `[SYM EXPR]` or `(EXPR as: SYM)`.
Parsed with `gather_bindings` (see helpers). Matcher shape: **BINDINGS** in
[MATCHER.md](MATCHER.md).

**Use-case:** Lexical bindings for the duration of the body. Unnamed let pushes a
child namespace (PUSH_NS), binds names to compiled values, runs the body, and
pops (POP_NS). Named let expands to an immediately-invoked named lambda:
`((lambda NAME [args...] BODY...) val...)`, so the name is bound in the
function's scope for recursion.

**Behaviour:** Unnamed: `child_namespace` with the binding names and value
expressions; body compiled with `helper_begin`. Named: rewrite to
`(compile/call (compile/lambda NAME [args...] BODY...) val...)` via `pycons`.

**Examples:**

```scheme
;; Unnamed let
(let [[x 1] [y 2]] (call + x y))

;; Named let (e.g. loop)
(let loop [[n 10]]
  (call loop ...))
```

## compile/cond

**Symbol:** `compile/cond`

**Syntax:** `(cond [TEST BODY...] [TEST BODY...] ... [else: BODY...])`

**Use-case:** Multi-branch conditional. Evaluates clauses in order; the first
truthful test's body is evaluated and returned. No match yields `None`. The
`else:` keyword as test is always true (catch-all).

**Behaviour:** For each clause `(test body)`, emits LABEL, compiles test,
JUMP_FALSE to next clause, compiles body with `helper_begin`, JUMP to done.
If test is `else:`, compiles body and breaks. If no else clause, emits CONST
None for the fall-through case.

**Examples:**

```scheme
;; Empty cond → None
(cond)

;; Single clause
(cond [True 100])

;; else-only
(cond [else: 100])

;; Multi-clause with else fallthrough
(cond
  [False 100]
  [True 101]
  [else: 102])
```

**Note:** The higher-level forms `compile/if`, `compile/when`, and
`compile/unless` are macros in `koskari/bootstrap/_conditionals.ki` (see [MACROS.md](MACROS.md)).

## compile/switch

**Symbol:** `compile/switch`

**Syntax:** `(switch VALUE [COMPARE-LIST BODY...] ... [else: BODY...])`

**Use-case:** Multi-way equality branching against one discriminant value.
`VALUE` is evaluated once, then each clause compares one or more candidate values
from `COMPARE-LIST` against `VALUE` in order. On first match, that clause body
is evaluated and returned. If no clause matches, `else:` is used when present;
otherwise the form yields `None`.

**Behaviour:** Requires at least one argument (`VALUE`). Compiles `VALUE` once
and keeps it on the stack across case checks. For each non-else clause, the
clause test must be a pair/list (`COMPARE-LIST`); otherwise `SpecialError` is
raised (`"switch compare must be a list of values"`). For each element of that
list, the compiler emits one compare path against `VALUE`:

- match: `SWITCH_EQ` pops the candidate and `VALUE` and jumps to the clause body
- no match: `SWITCH_EQ` pops only the candidate, keeps `VALUE`, and falls
  through to the next candidate (or the next clause after the last candidate)

Clause bodies are compiled via `helper_begin`. The `else:` clause must be last.
Entering `else:` pops the retained `VALUE` before compiling its body. After any
successful clause, control jumps to a shared done label. If no clause matches
and no else is present, the remaining `VALUE` is popped and `None` is pushed.

The head may be written as `switch` or `compile/switch`; compiler lookup resolves
`switch` to `compile/switch`.

**Expected lowered shape from layout/switch:**

```scheme
(switch VALUE
  ((COND1 COND2 ...) (begin BODY...))
  (else: (begin BODY...)))
```

This shape is valid because each clause body is still a list of forms for
`helper_begin`; when it contains one `compile/begin` form, that form performs
the sequencing.

**Examples:**

```scheme
;; Direct s-expression form
(switch 5
  [[1] "one"]
  [[2] "two"]
  [[5 6] "five-or-six"]
  [else: "meh"])
;; -> "five-or-six"

;; No match with else
(switch 5
  [[1] "one"]
  [[2 3] "two-or-three"]
  [else: "meh"])
;; -> "meh"

;; No match and no else
(switch 5
  [[1] "one"]
  [[2] "two"])
;; -> None
```

**Tests:** `tests/compile/specials/test_switch.py`,
`tests/layout/handlers/test_switch_layout.py`

## compile/match

**Symbol:** `compile/match`

**Syntax:** `(match SUBJECT [[PATTERN] BODY...] ... [else: BODY...])`

**Use-case:** Structural pattern matching against one subject value. `SUBJECT`
is evaluated once, then each arm's pattern is tried in order. The first
matching arm binds its captured names into the enclosing scope and runs its
body, whose value is the result of the form. `else:` always matches and must
be last; with no matching arm and no `else:` the form yields `None`. The
pattern language is the case-pattern dialect
([MATCHER.md](MATCHER.md) § Runtime match/case).

**Behaviour:** Requires at least one argument (`SUBJECT`); otherwise
`SpecialError` (`"match requires a subject"`). Each non-else clause must be a
pair/list (`"match clause must be a list"`) whose first element is the
**pattern delimiter** — a list holding one pattern form or the multi-token
`::` spelling of a typed capture. The delimiter is a pure container read with
`pair`/`nil` checks only. Classification errors from the dialect surface as
`SpecialError` at the clause's position.

Per arm the pattern is lowered to its node tables
(`TableBuilder().lower(MATCH(...))`), analysed as an arm
(`analyse(tables, arm=True)`), and from that to instructions. The root
scope's slot names supply the binding names (ordered dedup — `ONEOF` branches may declare the same slot);
the extern table lists every name the pattern resolves at match time (types,
classes, predicates, extractors, symbol mapping keys). Each extern is passed
through `request_var` so closure-bound names used only in a pattern are still
captured.

The subject stays on the stack across the arm chain (same discipline as
`compile/switch`). Each arm's instructions are emitted in place by
`lower_arm` (`koskari/matcher/emitter.py`): a root that is one element test
tests the subject in place, any other root walks a cursor over a copy, and a
miss jumps with the subject on the stack to the next arm whose outcome is
not yet known -- past the following arms whose gate, their first type test,
must miss too, or just past the next arm's same `CORE` gate when this arm
passed it. A root capture is stored into its variable as soon as its value
is tested, so a missed arm may leave variables it stored. A hit consumes the
subject and falls into the body; the arm's fail entries are emitted after
the body.
Only a slot that fired is written -- an unbound optional slot raises
`NameError` when read. Binding names are `declare_var`'d in the enclosing
scope; bindings persist after the form (arms are not isolated scopes).

A clause may carry a **guard** between the delimiter and the body:
`[[PATTERN] when: COND BODY...]` (or `unless:`). A guard keyword with no
expression raises `SpecialError` (`"match guard requires an expression"`).
With a guard, the arm's instructions bind the captures and leave the subject
on the stack; the guard expression compiles after that bind and a `JUMP_FALSE`
(`when:`) or `JUMP_TRUE` (`unless:`) falls to the next arm with the subject
intact -- captures persist across a failed guard. A passing guard pops the
subject and commits to the body.

Clause bodies are compiled via `helper_begin`; after any successful arm,
control jumps to a shared done label. Entering `else:` pops the retained
subject before its body. Exhausting all arms without `else:` pops the subject
and pushes `None`.

The head may be written as `match` or `compile/match`; compiler lookup
resolves `match` to `compile/match`.

**Expected lowered shape from layout/match:**

```scheme
(match SUBJECT
  [[PATTERN] BODY...]
  [[PATTERN] when: COND BODY...]
  [else: BODY...])
```

The layout wraps each `case` header into the clause delimiter, so layout and
s-expression forms produce identical clauses.

**Examples:**

```scheme
;; sequence destructure with rest
(match data
  [[#[a b *: rest]] rest]
  [else: 0])
;; data = #(1 2 3)  ->  (2 3)

;; whole-value typed capture, multi-token spelling
(match data
  [[x :: int] x]
  [else: "not an int"])
;; data = 7  ->  7

;; class pattern and guard
(match p
  [[Point[x y]] when: (> x y) "descending"]
  [[Point[x y]] "ascending-or-equal"]
  [else: "not a point"])

;; mapping with a literal and a bound key
(match msg
  [[#{"kind": "job" "url": u}] u]
  [[#{"kind": k}] k]
  [else: "other"])
```

**Tests:** `tests/compile/specials/test_match.py`,
`tests/layout/handlers/test_match_layout.py`,
`tests/lib/opcode/test_match_case.py`

## compile/and

**Symbol:** `compile/and`

**Syntax:** `(and EXPR ...)`

**Use-case:** Short-circuit conjunction. Evaluates expressions left-to-right
and returns the first falsy value, skipping the rest. If all values are truthy,
returns the last value. Zero arguments yields `True` (the identity for and).
Mirrors Python's `and` operator.

**Behaviour:** Zero args: emits `CONST True`. One arg: compiles it directly.
Multiple args: compiles each expression in order; after each non-last expression,
emits `JUMP_AND done`. `JUMP_AND` pops TOS — if it is falsy, pushes it back and
jumps to `done` (short-circuit); if truthy, discards it and falls through so the
next expression can be evaluated. The last expression is compiled without a jump
and its value remains on the stack as the result. A `LABEL done` is appended.
No `POP` is needed between terms because `JUMP_AND` already consumes TOS on
the fall-through path.

**Opcodes emitted:** `CONST True` (zero args) or `JUMP_AND` (one per non-last
term).

**Examples:**

```scheme
(and)             ; → True
(and 42)          ; → 42
(and 1 2 3)       ; → 3   (all truthy, last value)
(and 1 None 3)    ; → None (short-circuit at second term)
(and False 99)    ; → False
```

**Tests:** `tests/compile/specials/test_cond.py`

## compile/or

**Symbol:** `compile/or`

**Syntax:** `(or EXPR ...)`

**Use-case:** Short-circuit disjunction. Evaluates expressions left-to-right
and returns the first truthy value, skipping the rest. If all values are falsy,
returns the last value. Zero arguments yields `False` (the identity for or).
Mirrors Python's `or` operator.

**Behaviour:** Zero args: emits `CONST False`. One arg: compiles it directly.
Multiple args: compiles each expression in order; after each non-last expression,
emits `JUMP_OR done`. `JUMP_OR` pops TOS — if it is truthy, pushes it back and
jumps to `done` (short-circuit); if falsy, discards it and falls through so the
next expression can be evaluated. The last expression is compiled without a jump
and its value remains on the stack as the result. A `LABEL done` is appended.
No `POP` is needed between terms because `JUMP_OR` already consumes TOS on
the fall-through path.

**Opcodes emitted:** `CONST False` (zero args) or `JUMP_OR` (one per non-last
term).

**Examples:**

```scheme
(or)              ; → False
(or 42)           ; → 42
(or None False 0) ; → 0   (all falsy, last value)
(or None 99 0)    ; → 99  (short-circuit at second term)
(or False 42)     ; → 42
```

**Tests:** `tests/compile/specials/test_cond.py`

## compile/try

**Symbol:** `compile/try`

**Syntax:** `(try BODY CLAUSE...)`

where each `CLAUSE` is `(EXCEPTMATCH BODY...)` and `EXCEPTMATCH` is one of:

- `[TYPEEXPR]`, `[SYM TYPEEXPR]`, or `[TYPEEXPR as: SYM]` — USE form; type-only
or binding.
- `except:` — bare catch-all; catches any exception without a type check or binding

In addition, two keyword-head clauses are accepted:

- `(else: BODY...)` — run when the try body completed without exception
- `(finally: BODY...)` — always run; must be last

**Use-case:** Exception handling. Runs BODY; on exception, matches against
clauses in order and runs the first matching handler. Optional `else:` runs
when no exception occurred. Optional `finally:` always runs (on normal exit
or exception). At least one except-style clause or `finally:` is required.

**Behaviour:** Uses PUSH_TRY, CLEAR_TRY, POP_TRY, PUSH_FINALLY, POP_FINALLY.
Exception handlers use EXCEPTION_MATCH, EXCEPTION_CLEAR, EXCEPTION opcodes.
The bare `except:` form is lowered to an `else:` clause in the internal
`compile/cond` dispatch so no EXCEPTION_MATCH is emitted; uncaught exceptions
re-raise via compile/raise unless a bare handler is present. `else:` runs
between CLEAR_TRY and POP_TRY; `finally:` runs after cleanup.  Expressions in
`finally:` are compiled for side effects only; they do not replace the value
of the try form (including a pending `compile/return` from the try or except
paths).

**Examples:**

```scheme
;; Type-only catch
(try (risky-call)
  [[Exception] (handle-exception)])

;; Named binding
(try (parse input)
  [[e ValueError] (call log e)])

;; Bare catch-all
(try (risky-call)
  [except: (handle-anything)])

;; Try/else/finally
(try (do-work)
  [else: (success)]
  [finally: (cleanup)])

;; Full form
(try (do-work)
  [[Exception] (handle-exc)]
  [else: (on-success)]
  [finally: (cleanup)])
```

**Tests:** `tests/compile/specials/test_try.py`

## compile/raise

**Symbol:** `compile/raise`

**Syntax:** `(raise)` or `(raise EXPR)`

**Use-case:** Re-raise the current exception (no arg) or raise a new exception
(EXPR). Used internally by try for re-raise on uncaught.

**Behaviour:** With no arg, emits RAISE 0 (re-raise). With EXPR, compiles EXPR,
emits RAISE 1 (raise the value as exception).

**Examples:**

```scheme
(raise)
(raise (ValueError "invalid"))
```

## compile/return

**Symbol:** `compile/return`

**Syntax:** `(return VAL ...)` — variadic.

| Form                        | Result                                            |
|-----------------------------|---------------------------------------------------|
| `(return)`          | returns `None`                                    |
| `(return VAL)`      | returns `VAL`                                      |
| `(return VAL ...)`  | returns a `tuple` of the values                    |
| `(return K: V ...)` | returns a `values` object over the keyword pairs   |

**Use-case:** Return from the current function and transfer control back to the
caller. `return` is variadic: two or more positional arguments return a tuple,
and keyword arguments return a multi-value `values` object. Consume the result
with tuple indexing or with `compile/define-values` / `compile/let-values`.

**Behaviour:** Compiles each positional argument in turn and emits `RETURN N`,
where `N` is the argument count: `RETURN 0` returns `None`, `RETURN 1` returns
the single value, and `RETURN N` (for `N > 1`) leaves the values on the stack
for the opcode to package as a tuple. A keyword argument anywhere in the
argument list or a `**:` expands the form to `(compile/return (#values ...))`, so
`(compile/return a: 1 b: 2)` compiles as `(compile/return (#values a: 1 b: 2))`
and returns a `values` object built natively, with no read of the name
`values`; positionals may sit beside the keywords. A `*:` with no keyword
or `**:` expands to `(compile/return (#tuple ...))` and returns a tuple.

At runtime, when the frame has a parent (e.g. normal CALL), RETURN walks the
dynamic chain with handle(RETURN), runs FINALLY if present, detaches the frame,
and delivers the value to the parent (opcode returns `EVAL_CONTROL_RETURNED()`
or `EVAL_NORMAL()`). When the frame has no parent or its parent is the generator
node (KOS_DYN_GEN), RETURN returns `EVAL_RETURN(val)`; `eval_event_return`
delivers and `koskari_eval` exits with `KOS_RES_RETURN`.

A `reset` body and a `shift` handler are functions, so a RETURN written in
either returns from it, and its value is the reset's: the frame on a prompt
ends the prompt when it returns, and the value goes below the prompt.

**Examples:**

```scheme
(return)                  ;; -> None
(return result)           ;; -> result
(return a b c)            ;; -> #(a b c)  (a tuple)
(return a: a b: b c: c)   ;; -> values(a=a, b=b, c=c)
```

## compile/check-exception

**Symbol:** `compile/check-exception`

**Syntax:** `(check-exception TYPE ...)`

**Use-case:** Internal form used by compile/try. Checks if the current
exception matches any of the given types; if so, clears the exception and
continues; otherwise falls through.

**Behaviour:** Compiles each TYPE, emits EXCEPTION_MATCH with the count.
Used inside the cond built by _except.

**Examples:** Internal use only; not normally written by users.

## compile/clear-exception

**Symbol:** `compile/clear-exception`

**Syntax:** `(clear-exception)`

**Use-case:** Internal form. Clears the current exception state.

**Behaviour:** Emits EXCEPTION_CLEAR. No arguments.

## compile/load-exception

**Symbol:** `compile/load-exception`

**Syntax:** `(load-exception)`

**Use-case:** Internal form used by try handlers. Pushes the current exception
value onto the stack (e.g. for binding with as: NAME).

**Behaviour:** Emits EXCEPTION. No arguments.

## compile/while

**Symbol:** `compile/while`

**Syntax:** `(while TEST BODY... [else: ELSEBODY])`

**Use-case:** Loop that runs body while TEST is truthy. Supports `compile/break`
and `compile/continue` inside the body. An optional `[else: ELSEBODY]` clause
runs only when the loop exits because TEST is false (i.e. not via
`compile/break`); its value becomes the loop's expression value. Without an
else clause the loop evaluates to `None`. In block syntax, the same clause comes
from an `else:` peer; see `layout/while` in [LAYOUTS.md](LAYOUTS.md).

**Behaviour:** Emits PUSH_LOOP (break target after POP_LOOP). The continue
target is the first instruction after PUSH_LOOP. Compiles TEST; on false,
jumps to the loop exit label. Compiles the body with `helper_begin`, then
CONTINUE 1 back to the test. On normal exit (test false), when an else body is
present, emits CLEAR_LOOP, compiles ELSEBODY, then POP_LOOP, which delivers
the else result from the region's stack. The region is disabled while the
else body runs, so a `compile/break` or `compile/continue` written there
belongs to the enclosing loop. User `compile/break` from the body jumps to
the break target with its value and does not run the else clause.

**Examples:**

```scheme
;; Simple loop
(while x
  (call append c x)
  (setq x (call - x 1)))

;; With break
(while True
  (cond [done (break result)]
                [else: (call step)]))

;; Else runs when TEST becomes false
(while x
  (setq x (call - x 1))
  [else: "done"])
```

**Tests:** `tests/compile/specials/test_while.py`

## compile/for-each

**Symbol:** `compile/for-each`

**Syntax:** `(for-each [BINDING EXPR] BODY... [else: ELSEBODY])`

**Use-case:** Iterate over the sequence produced by EXPR, binding each element
to BINDING and evaluating BODY on each iteration. Supports `compile/break` and
`compile/continue` inside the body. An optional trailing **`[else: ELSEBODY]`**
keyword clause runs only when the iterator is exhausted naturally (i.e. not via
`compile/break`); its value becomes the loop's expression value. Without an
else clause the loop evaluates to `None`. In block syntax, the same clause comes
from an `else:` peer; see `layout/for-each` in [LAYOUTS.md](LAYOUTS.md).

**Behaviour:** Emits CONST None (default loop result), compiles EXPR (the
iterable), then PUSH_FOREACH whose break target is set to a label after
POP_FOREACH. The continue target (first instruction after PUSH_FOREACH) is
ITER_NEXT. On each iteration, ITER_NEXT pushes the next value or jumps to the
else label on exhaustion. The value is stored with VAR_STORE into the binding
name. The body is compiled with `helper_begin`; CONTINUE 0 resets the stack
block and jumps back to ITER_NEXT.

On exhaustion, CLEAR_FOREACH marks natural exit and disables the region.
When an else body is present, it is compiled next and POP_FOREACH delivers
its value from the region's stack; a `compile/break` or `compile/continue`
written in the else body belongs to the enclosing loop, since this one has
finished. When there is no else body, POP_FOREACH pushes the region's result
(None unless a `compile/continue` set one). User `compile/break` from the
body jumps to after_pop with its value already on the parent stack.

**Examples:**

```scheme
;; Basic iteration; loop value is None
(for-each [i items]
  (call append result i))

;; Else fires when iterator exhausts without a break
(for-each [i items]
  (cond
    [(call > i 4) (break)]
    [else: (call append result i)])
  [else: "finished"])

;; Break with a value
(for-each [i items]
  (cond
    [(call eq i target) (break "found")]
    [else: None]))
```

**Tests:** `tests/compile/specials/test_for_each.py`

## compile/globals

**Symbol:** `compile/globals`

**Syntax:** `(globals)`

**Use-case:** Obtain the module globals namespace for the current frame:
walk `KosNamespace_PARENT` from the frame's namespace to the outermost parent
(analogous to Python's `globals()`). Useful for reflection, explicit binding
into the module namespace, or passing the globals dict to APIs that expect it.

**Behaviour:** Emits `GLOBALS` (argument 0). Pushes that namespace onto the
stack as the expression's value. Any arguments are rejected with `SpecialError`.

**Examples:**

```scheme
;; Module globals namespace for the current frame
(globals)
```

**Implementation:** `koskari/compile/specials/variables.special_globals`

**Tests:** `tests/compile/specials/test_namespace_specials.py`

## compile/vars (zero operands)

**Symbol:** `compile/vars`

**Syntax:** `(vars)`

**Use-case:** Obtain the current frame's namespace, analogous to Python's
`locals()`. `(vars OBJ)` is the unary object form (see the unary object table
below); the choice is made at compile time by arity.

**Behaviour:** Emits `LOCALS` (argument 0). Pushes the current frame's namespace
onto the stack. In value position `vars` is Python's builtin; the runtime
replacement is `koskari-vars`, a `KosCallable` singleton (`koskari/lib/domain.c`)
whose install runs while the caller's frame is current, so a zero-argument call
returns the calling evaluation's namespace (tail position included). With an
object it returns the object's `__dict__`.

Namespace objects repr as one line naming the type, the scope name, the parent
by name, and each own `name=value` (an unbound slot shows `<unbound>`, a Ref
slot its value):

```text
<Namespace f1 in __main__: a=1 scale=2>
```

**Examples:**

```scheme
(vars)
```

**Implementation:** `koskari/compile/specials/object.special_vars`

**Tests:** `tests/compile/specials/test_namespace_specials.py`,
`tests/importer/test_vars_and_repr.py`

## compile/gensym-partial

**Symbol:** `compile/gensym-thunk`

**Syntax:** `(gensym-thunk BODY ...)`

**Reader — thunk syntax:** In s-expression mode, `{BODY ...}` is **thunk syntax**
(also called **the thunk form**). It reads as `(compile/gensym-thunk BODY ...)`
— the same special with no extra macro. Nested `{...}` inside `BODY` read as
nested `(compile/gensym-thunk ...)`. The head `gensym-partial` also resolves
to this special via the usual `compile/` prefix. See
[archive/brace-lambdas-gensym-partial.md](archive/brace-lambdas-gensym-partial.md)
for the full language design.

**Use-case:** Short anonymous callables with inferred parameters: positional
placeholders `%1`, `%2`, … (contiguous from `%1`), optional rest from `...`
(Python `Ellipsis` at the call sites, lowered to `*` and a rest binding), and
zero-argument thunks when no placeholders appear. Handy for callbacks and
point-free-style partial application without writing `compile/lambda` formals by
hand.

**Behaviour:** Walks the body forms (rewrite everywhere; no quote boundary).
Symbols matching `%` + a positive integer (no leading zeros) are replaced by
fresh gensyms; repeated `%n` shares one binding. `...` is replaced by `*:`
list segments (`keyword("*")` and the rest gensym) for interop with
`compile/call`. Subtrees whose head is `gensym-thunk` or
`compile/gensym-thunk` are left unchanged (no recursion into the cdr).
After rewriting, placeholders must be contiguous `%1` … `%N`; otherwise
`SpecialError`. Builds inferred **formals** for `compile/lambda` (positionals in
order, then `*` and rest if `...` appeared) and returns the source form
`(compile/lambda FORMALS . BODY)` for the compiler to compile (same lowering
pattern as other macros that expand to a lambda).

**Examples:**

```scheme
;; Unary: { (+ %1 1) }  =>  thunk taking one argument
(gensym-thunk (+ %1 1))

;; Thunk syntax in source
{ (print "hello") }

;; Thunk returning 99
{ 99 }

;; Variadic rest: ... in the body becomes * and a rest formal
(gensym-thunk (f ...))
```

**Tests:** `tests/compile/specials/test_thunk.py`

## compile/break

**Symbol:** `compile/break`

**Syntax:** `(break)` or `(break VAL)`

**Use-case:** Exit the innermost loop (`compile/while` or `compile/for-each`),
optionally with a result value.

**Behaviour:** Compiles optional VAL (or pushes None), emits BREAK with count
0 or 1. Runtime unwinds to the loop's break target and pushes the result.
The target is the nearest enabled loop of the same frame, found at run time
(`kos_dyn_find_loop`). A `reset` body and a `shift` handler are functions,
so they, and an applied continuation's copy of the body, reach only loops
opened inside them. With no loop found it raises
`RuntimeError("break outside loop")`.

**Examples:**

```scheme
(break)
(break 99)
```

## compile/continue

**Symbol:** `compile/continue`

**Syntax:** `(continue)` or `(continue VAL)`

**Use-case:** Restart the innermost loop iteration. Must be inside a
`compile/while` or `compile/for-each` body.

**Behaviour:** Compiles optional VAL (or pushes None), emits CONTINUE with
count 0 or 1. Runtime jumps to the loop's continue target (loop head for while,
ITER_NEXT for for-each). The loop is found as BREAK finds it, and with no
loop found it raises
`RuntimeError("continue outside loop")`.

**Examples:**

```scheme
(continue)
(continue last-value)
```

**Tests:** `tests/compile/specials/test_cond.py`, `tests/compile/specials/test_while.py`

## compile/yield

**Symbol:** `compile/yield`

**Syntax:** `(yield VAL ...)` — variadic.

| Form                       | Result                                          |
|----------------------------|-------------------------------------------------|
| `(yield)`          | yields `None`                                   |
| `(yield VAL)`      | yields `VAL`                                     |
| `(yield VAL ...)`  | yields a `tuple` of the values                  |
| `(yield K: V ...)` | yields a `values` object over the keyword pairs |

**Use-case:** Yield a value from a generator (or coroutine). Suspends the
current frame and returns the value to the driver; resumption is via
`send(value)` or `throw()`. `yield` is variadic: two or more positional
arguments yield a tuple, and keyword arguments yield a multi-value `values`
object. Consume the result with tuple indexing or with
`compile/define-values` / `compile/let-values`.

**Behaviour:** Compiles each positional argument in turn and emits `YIELD N`,
where `N` is the argument count: `YIELD 0` yields `None`, `YIELD 1` yields the
single value, and `YIELD N` (for `N > 1`) leaves the values on the stack for
the opcode to package as a tuple. A keyword argument anywhere in the argument
list or a `**:` expands the form to `(compile/yield (#values ...))`, so
`(compile/yield a: 1 b: 2)` compiles as `(compile/yield (#values a: 1 b: 2))`
and yields a `values` object built natively, with no read of the name
`values`; positionals may sit beside the keywords. A `*:` with no keyword
or `**:` expands to `(compile/yield (#tuple ...))` and yields a tuple.

At runtime, when the frame has a parent that is **not** the generator node
(e.g. a nested CALL inside a generator), YIELD detaches the frame, pushes the
value onto the parent stack, and returns 0 so the loop continues in the caller.
When the frame's parent is the generator boundary (KOS_DYN_GEN) or there is
no parent, the generator consumes the yield: the dynamic chain is frozen, the
generator suspends, and control returns to the driver as a yield. On resume,
the sent value is pushed onto the stack and execution continues at the next
instruction.

The generator is the nearest GEN outward from the running frame
(`kos_dyn_yield_gen`). With no GEN it raises
`RuntimeError("yield outside generator")`. A `yield` written in a `reset`
body or a `shift` handler is a `SpecialError` at compile time: those are
functions, not generators. One in a function defined within either yields
for that function.

**Examples:**

```scheme
(yield)                          ;; -> None
(yield (call get-next))  ;; -> the computed value
(yield a b c)                    ;; -> #(a b c)  (a tuple)
(yield a: a b: b c: c)           ;; -> values(a=a, b=b, c=c)
```

## compile/yield-from

**Symbol:** `compile/yield-from`

**Syntax:** `(yield-from EXPR)` — exactly one argument.

**Use-case:** Delegate to another iterable or async-iterable and yield each
produced value through the current async generator, analogous to Python's
`yield from`. Prefer this over `compile/for-each` plus `compile/yield` when you
only forward an entire sequence (for example `(compile/call items data)` for
`dict.items()`).

**Behaviour:** Compiles `EXPR` onto the stack, emits `YIELD_FROM` with operand
`0`, then emits `CONST None` so control can continue after delegation completes
(see `koskari/compile/specials/continuations.py`). At runtime the opcode
consumes the iterable value on TOS, classifies it (sync iterator or generator,
Python async iterator or async generator, Koskari async generator), rejects bare
coroutines, and drives the delegate until exhaustion while forwarding yields and
send/throw/close semantics. Like `compile/yield`, participating code is marked
with `KOS_CODE_YIELDS`. Full stack and suspension details are in
`design/OPCODES.md` (KOS_OP_YIELD_FROM) and `koskari/lib/opcode/YIELD_FROM.c`.

**Examples:**

```scheme
(yield-from (call items data))

;; Same consumer-visible values as:
(for-each [pair (call items data)]
  (yield pair))
```

**Tests:** `tests/compile/specials/test_yield_from_special.py`,
`tests/lib/opcode/test_yield_from.py`

## compile/await

**Symbol:** `compile/await`

**Syntax:** `(await)` or `(await EXPR)` — zero or one argument.

**Use-case:** Koskari runs code under an async evaluator: ordinary Python calls
that return a coroutine or awaitable are **auto-awaited** at the CALL boundary,
so their final value is what you usually see on the stack. You rarely need an
explicit await for those paths. `compile/await` exists for values that are
**not** eagerly awaited—most importantly values produced by the **`defer`**
builtin (`defer(fn, *args, **kwds)` in Python; see `design/api/types.md` and
`design/api/defer-coroutine.md`). A defer is a single-shot await handle: the
wrapped call runs at **defer construction** (without auto-await on its result),
but the VM does **not** auto-await the defer itself, so you can pass the handle
around and choose **when** to await delegation or a cached sync result.
Use `(compile/await EXPR)` when `EXPR` evaluates to such a defer (or any other
awaitable you need to await explicitly at this program point).

With **no arguments**, `compile/await` emits a **bare** cooperative suspend
(`AWAIT` with stack count `0`) and then **`CONST None`** so the expression’s
value is `None`.

**Behaviour:** With one argument, compiles `EXPR` onto the stack, then emits
`AWAIT` with operand **1** (one stack element). The opcode pops TOS, dispatches
the awaitable, and may return `EVAL_AWAIT(val)` or push the resolved value.
With zero arguments, emits `AWAIT` with operand **0** then `CONST None`. See
`design/OPCODES.md` (KOS_OP_AWAIT) and `koskari/lib/opcode/AWAIT.c`.

**Examples:**

```scheme
;; Await a defer stored in d (defer was used so d is not auto-awaited)
(await d)

;; Cooperative suspend only; value of the form is None
(await)
```

**Tests:** `tests/compile/specials/test_await_special.py`

## compile/parameterize

**Symbol:** `compile/parameterize`

**Syntax:** `(parameterize BINDINGS BODY ...)`

**Bindings:** Same as let: list of `[SYM EXPR]` or `(EXPR as: SYM)`; parsed with
`gather_bindings`.

**Use-case:** Temporarily rebind dynamic parameters for the duration of the
body. Parameters are read by `parameterq`, by the `parameter` builtin, or
through a `ParamRef`. When the body runs those reads see the parameterized
values; when the block exits the previous bindings are restored. At least one
binding is required.

**Behaviour:** Compiles each value expression onto the stack (first binding
deepest, last at TOS), emits PUSH_PARAM with a constant names tuple, compiles the
body with `helper_begin`, then emits POP_PARAM. Uses the VM's PARAM extent;
restore on exit (and on unwind) is handled by the evaluator. The extent's cells
go into the running context's shadow table, never the domain root scope.

**Examples:**

```scheme
;; Parameterize format; consumer pretty reads it via (parameterq format)
(parameterize [[format "woot %r woot"]]
  (call pretty 100))

;; Multiple parameters
(parameterize [[a 100] [b 101]]
  (call check_both))
```

See `tests/compile/specials/test_parameterize.py` for full consumer-style tests.

## compile/parameter

**Symbol:** `compile/parameter`

**Syntax:** `(parameter NAME [DEFAULT])`

**Use-case:** Read a parameter by literal name. This is what `parameterq`
expands to; the `parameter` builtin remains for names computed at runtime.

**Behaviour:** Resolves the enclosing `parameterize` extent, then the root scope
of the current domain. Neither store is written and neither gains an entry on a
miss. With no `DEFAULT` a miss raises `NameError`. A `DEFAULT` that compiles to
a single CONST is folded into `PARAM_CONST`; otherwise the expression is
compiled and `PARAM` is emitted with a count of 1, so the stacked value answers
a miss.

**Examples:**

```scheme
;; unbound name raises NameError
(parameter verbose)

;; literal default folds into the instruction
(parameter verbose False)

;; computed default is evaluated and left on the stack
(parameter verbose (call default-for 'verbose))
```

## compile/dyn-wind

**Symbol:** `compile/dyn-wind`

**Syntax:**

- **Positional:** `(dyn-wind BEFORE BODY AFTER)` — three elements in fixed order; `BEFORE` and/or `AFTER` may be `nil`.
- **Keyword:** `(dyn-wind [before: BEFOREBODY...] [body: BODY...] [after: AFTERBODY...])` — top-level lists with marker keywords; omitted segments default to nil; order is arbitrary.

**Use-case:** Dynamic-wind extent: run the before segment on entry, the body in the middle, the after segment on exit. Both segments run again on each continuation transfer across the extent (multi-shot). Body is compiled as `(compile/begin ...)`.

**Segments:** Each of before and after is compiled as an aside, a Code carried in the PUSH_WIND's ASIDE field, in the scope the `dyn-wind` is written in, and runs in a frame of its own over the namespace live at the PUSH_WIND. A `var` in a segment declares a name of the enclosing scope. A `return` ends the segment; a `break` or `continue` does not reach a loop around the `dyn-wind`. A `yield` written in a segment is refused at compile time (`SpecialError`, "before cannot yield" / "after cannot yield"); one in a function defined within it belongs to that function. A segment's value is discarded.

**Behaviour:** The form accepts either positional or keyword syntax. Detection: if any top-level element is a pair whose `car` is keyword `before:`, `body:`, or `after:`, keyword mode is used; otherwise positional mode. In keyword mode, segments are identified by their marker; missing segments are nil. Body is required; at least one of before or after is required. A falsy literal such as `0` in a segment's place is a segment, not an absent one. Each present segment is compiled as an aside (its instructions, RETURN 1). Emits: PUSH_WIND with the extra row `(before, after, 0, 0)` carrying them, `None` for an absent one, the body, and POP_WIND.

**Examples:**

```scheme
;; Positional: before, body, after
(dyn-wind
  (begin (call setup))
  (begin (call work) result)
  (begin (call teardown)))

;; Positional: after only (before = nil)
(dyn-wind nil
  (begin 42)
  (begin (call cleanup)))

;; Keyword: before, body, after
(dyn-wind
  (before: (call setup))
  (body: (call work) result)
  (after: (call teardown)))

;; Keyword: body and after only (before omitted)
(dyn-wind
  (body: 42)
  (after: (call cleanup)))
```

**Tests:** `tests/compile/specials/test_dyn_wind.py`

## with

**Symbol:** `compile/with`

**Syntax:** `(with [name? expr] body ...)`

Optional `name` binds the context manager's enter result for the body. If
omitted, only `expr` and `body ...` are given (no binding).

**Use-case:** Context manager local to its body: evaluate `expr` to get a
manager, call enter (auto-await if needed), run body in a fresh operand stack
block, then call exit on normal or exception exit, and on a return, break or
continue through it. A continuation transfer runs neither: a shift's abort
or a continuation call that leaves an active `with` unlinks it without
calling exit, and a continuation's copy does not call enter again.

**Behaviour:** Compiles `expr`, emits PUSH_WITH with optional name (constant
pool index or no-binding sentinel), compiles body with `helper_begin`, emits
POP_WITH. PUSH_WITH looks up the WITH extent at its PC and stores
`resume_pc = pop_pc + 1` on the node for use when exit swallows an exception.
The expression value is always `None`. Both sync and async context managers
are supported (VM auto-awaits enter/exit when they return awaitables). See
[interpreter/with-dyn-with.md](interpreter/with-dyn-with.md).

**Tests:** Opcode tests (`tests/lib/opcode/test_with.py`) and special-form
tests (`tests/compile/specials/test_with.py`) cover sync and async
enter/exit, normal completion, and exception propagation/swallow.

**Examples:**

```scheme
;; With binding
(with [f (open-file path)]
  (call read-all f))

;; Without binding
(with [(make-lock)]
  (call do-work))
```

## dyn-with

**Symbol:** `compile/dyn-with`

**Syntax:** `(dyn-with [name? expr] body ...)`

Same syntax as `with`; optional `name` binds the enter result.

**Use-case:** Context manager that continuation transfers run (shift/reset,
undelimited call/cc): its node carries `KOS_DYN_CAP_WINDS`. Exit runs as
the goal leaves the extent and enter runs again when a goal re-enters it,
outermost extent first; each copy of a delimited continuation is a fresh
extent instance.

**Behaviour:** Same as `with` except emits PUSH_DYN_WITH and POP_DYN_WITH.
Expression value is always `None`. See
[interpreter/with-dyn-with.md](interpreter/with-dyn-with.md).

**Examples:**

```scheme
;; Capture continuation inside dyn-with; invoke outside runs exit then enter
(dyn-with [r (make-resource)]
  (call k (refq r)))
```

## compile/setq

**Symbol:** `compile/setq`

**Syntax:** `(setq SYM EXPR)`

**Use-case:** Store the value of EXPR into the variable named SYM (must already
exist in scope or be requested from an enclosing scope). The form evaluates to
None.

**Behaviour:** Requests the variable name, compiles EXPR, emits VAR_STORE, then
pushes CONST None so the form has a value.

**Note:** The `set!` macro expands symbol assignment to this form; multi-value
assignment uses `compile/setq-values`. Augmented symbol assignment uses
`compile/inplace`. Item and attribute in-place updates use
`compile/inplace-item` and `compile/inplace-attr` (via the `compile/inplace`
macro extension). Plain item/attr/ref stores use the corresponding set specials.
See [MACROS.md](MACROS.md).

**Examples:**

```scheme
(setq x 42)
(setq counter (call + counter 1))
```

## compile/setq-values

**Symbol:** `compile/setq-values`

**Syntax:** `(setq-values PATTERN VALUE)`

PATTERN is either a symbol (single store) or a list pattern in the same shape as
`compile/for-each` unpack bindings (including `*:` rest segments).

**Use-case:** Store into existing variables by unpacking the value of VALUE
according to PATTERN. Evaluates VALUE once, then assigns components (or the
whole value for a symbol pattern).

**Behaviour:** Requests write access for every binder in the pattern, compiles
VALUE, then emits unpack store bytecode via the same helper as unpack-style
`using` bindings (`declare=False`). The form evaluates to None.

**Note:** The `set!` macro expands `(set! (values pattern ...) value)` to
`(compile/setq-values [pattern ...] value)`; see [MACROS.md](MACROS.md).

**Examples:**

```scheme
(setq-values [a b] (call pair 1 2))
(setq-values [a *: b c] seq)

;; Via set! (see MACROS.md)
(set! (values x y) point)
```

**Implementation:** `koskari/compile/specials/variables.py` — `special_setq_values`

**Tests:** `tests/compile/specials/test_var_specials.py`

## compile/define-values

**Symbol:** `compile/define-values`

**Syntax:** `(define-values PATTERN VALUE)`

Same PATTERN shapes as `compile/setq-values`.

**Use-case:** Introduce new bindings and assign by unpacking the value of VALUE
according to PATTERN (parallel to `compile/define` for a single name).

**Behaviour:** Compiles VALUE, then emits unpack store bytecode with
`declare=True` for each binder (same helper as `compile/setq-values`, without
prior `request_for_write`). The form evaluates to None.

**Note:** The `let-values` macro sequences this form inside `let`; see
[MACROS.md](MACROS.md).

**Examples:**

```scheme
(define-values [a b] (call pair 1 2))
(define-values [a *: b c] seq)

;; Via let-values (see MACROS.md)
(let-values [(x y) point] (use x y))
```

**Implementation:** `koskari/compile/specials/variables.py` — `special_define_values`

**Tests:** `tests/compile/specials/test_var_specials.py`

## compile/inplace

**Symbol:** `compile/inplace`

**Syntax:** `(inplace OP VAR VALUE)`

**Use-case:** In-place update of a **symbol** binding: compute `VAR OP VALUE` and
store the result back into VAR. Equivalent to Python augmented assignment on a
local/global name (`x += 1`, `x &= mask`, etc.). OP is any numeric or bitwise
operator; VAR must be a symbol.

For item or attribute places, use **`compile/inplace-item`** or
**`compile/inplace-attr`** (normally via the **`compile/inplace`** macro
extension — see [MACROS.md](MACROS.md)).

**Behaviour:** Compiles VALUE, emits the corresponding VAR_INPLACE_* opcode (arg =
name constant index), then CONST None. The compiler may lower VAR_INPLACE_* to
FAST_INPLACE_* when VAR has a fixed slot. VAR_INPLACE_* uses Python in-place
operators (`PyNumber_InPlaceAdd`, etc.).

**Supported operators:** `+`, `-`, `*`, `/`, `//`, `%`, `**`, `@`, `<<`, `>>`,
`&`, `^`, `|` (and their `compile/` forms, e.g. `compile/+`, `compile/-`, etc.).

**Examples:**

```scheme
;; Via set! macro (see MACROS.md)
(set! x (+ x 1))    ; x += 1
(set! n (* n 2))    ; n *= 2
(set! bits (| bits mask))  ; bits |= mask

;; Direct use
(inplace + counter 1)
(inplace // total divisor)
```

**Implementation:** `koskari/compile/specials/object.py` — `special_inplace`

## compile/inplace-item

**Symbol:** `compile/inplace-item`

**Syntax:** `(inplace-item OP OBJ KEY VALUE...)`

**Use-case:** In-place update of an item slot: load `OBJ[KEY]`, compute
`current OP VALUE`, store the result back at `KEY`. Equivalent to augmented
assignment on a subscript (`d[k] += 1`). Normally reached via
`(inplace OP (item OBJ KEY) VALUE)` (see [MACROS.md](MACROS.md)).

**Behaviour:** One fused row reads the current item, applies the
operator (the `PyNumber_InPlace*` API, so mutable values such as lists and
sets are updated in place) to it and the VALUEs, and stores the result
back; multiple values (except for `**`, which takes exactly one) reduce
left-to-right through that row. When KEY and every VALUE are feeders (a
constant or a symbol) the special emits OBJ, KEY, the VALUEs, and
ITEM_INPLACE, and the compress pipeline folds a symbol OBJ and the KEY
into the row that names them, re-emitting the values ahead of it; a
single constant VALUE folds into the `_CONST` twin. Otherwise the
special names what a fold could not reach: a symbol OBJ under a
computed KEY emits VAR_ITEM_INPLACE with the key and values on the
stack, and a computed VALUE behind a symbol OBJ or a feeder KEY emits
VAR_ITEM_VAR_INPLACE, VAR_ITEM_CONST_INPLACE, ITEM_VAR_INPLACE, or
ITEM_CONST_INPLACE with the values on the stack. A named object or key
is fetched when the row runs, after the VALUEs. Evaluates to None.

**Supported operators:** Same set as `compile/inplace`.

**Examples:**

```scheme
;; Via compile/inplace macro extension
(inplace + (item vec 0) 1)
(inplace - (item d "count") step)

;; Direct use
(inplace-item + table key delta)
```

**Implementation:** `koskari/compile/specials/object.py` — `special_inplace_item`

**Tests:** `tests/compile/specials/test_inplace_specials.py`

## compile/inplace-attr

**Symbol:** `compile/inplace-attr`

**Syntax:** `(inplace-attr OP OBJ ATTR VALUE...)`

**Use-case:** In-place update of an attribute: load `OBJ.ATTR`, compute
`current OP VALUE`, store the result back. Equivalent to augmented assignment on
an attribute (`obj.x += 1`). ATTR must be a symbol. Normally reached via
`(inplace OP (attr OBJ ATTR) VALUE)` (see [MACROS.md](MACROS.md)).

**Behaviour:** When OBJ is a symbol, loads via VAR_ATTR and stores via
VAR_ATTR_STORE (object from the namespace). Otherwise compiles OBJ once, **DUP**
1, loads via ATTR, compiles the VALUEs, applies **OBJECT_INPLACE_*** (the
`PyNumber_InPlace*` API, so mutable values are updated in place; multiple
values reduce left-to-right through the single instruction), stores via
ATTR_STORE. Evaluates to None.

**Supported operators:** Same set as `compile/inplace`.

**Examples:**

```scheme
;; Via compile/inplace macro extension
(inplace + (attr obj count) 1)

;; Direct use
(inplace-attr + obj total amount)
```

**Implementation:** `koskari/compile/specials/object.py` — `special_inplace_attr`

**Tests:** `tests/compile/specials/test_inplace_specials.py`

## compile/refq

**Symbol:** `compile/refq`

**Syntax:** `(refq SYM)`

**Use-case:** Yield a mutable reference (Ref) to the variable named SYM. The
reference can be passed and later deref'd or stored into.

**Behaviour:** Requests the variable name and emits VAR_REF. The value on the
stack is a Ref for that name.

**Examples:**

```scheme
(refq my-var)
```

## compile/bindq

**Symbol:** `compile/bindq`

**Syntax:** `(bindq SYM EXPR)`

**Use-case:** Introduce a new binding SYM in the current scope with the value of
EXPR. The form evaluates to None.

**Behaviour:** Declares the variable name, compiles EXPR, emits VAR_BIND, then
pushes CONST None.

**Examples:**

```scheme
(bindq local 10)
```

## compile/var

**Symbol:** `compile/var`

**Syntax:**

- Declaration only: `(var NAME)`, `(var NAME :: TYPE)`, `(var NAME type: TYPE)`
- Declare and store: `(var NAME EXPR)`, `(var NAME :: TYPE EXPR)` (or `type: TYPE`)

`NAME` is a symbol. A pair in the name position is an unpacking pattern,
handled by the `extend-syntax var` arm in `_define_syntax.ki` (see
[MACROS.md](MACROS.md) § compile/var and compile/global), not by this special.

**Use-case:** Value binding in whatever namespace is live: function body,
class body, or module top level. `def` and `class` lower to it.

**Behaviour:** Declares `NAME` in the current scope (`declare_var`, with the
type expression when given). Declaration-only emits CONST None. Declare-and-store
compiles EXPR, emits `VAR_STORE`, then CONST None. The type is recorded as an
annotation binding; a class body collects these into `__annotations__`.
The value is not checked against the type.

**Examples:**

```scheme
;; Declaration only; assign later with setq
(var x)
(setq x 42)

;; Typed
(var x :: int)
(var y :: int 99)

;; Declare and store
(var y 99)
```

**Implementation:** `koskari/compile/specials/variables.special_var`

**Tests:** `tests/compile/specials/test_var.py`

## compile/global

**Symbol:** `compile/global`

**Syntax:** Same arms as `compile/var`: `(global NAME)`, `(global NAME EXPR)`,
and the `::` / `type:` variants.

**Use-case:** Explicit module binding for read and write from any depth. When
using strict resolution (KoskariPragma), writes to undeclared names raise at
compile time; `compile/global` opts a name into the module scope so that
setq/delq target the module binding rather than requiring a local declaration.
The `global def`, `global class` and `global syntax` prefix shapes and the
pattern arm are macros over this special (see [MACROS.md](MACROS.md)).

**Behaviour:** Calls `request_global(name)`. Declaration-only emits CONST None;
declare-and-store compiles EXPR and emits `VAR_STORE` into the module binding.
A local declaration of the same name conflicts; the conflict is judged where the
fragment merges into its body.

**Examples:**

```scheme
;; Explicit global; setq writes to module
(global x 1)
(setq x 42)

;; Shared counter across nested closures
((lambda []
   (global counter 0)
   (var inc (lambda []
     (setq counter (+ counter 1))
     counter))
   (inc)))
```

**Implementation:** `koskari/compile/specials/variables.special_global`

**Tests:** `tests/compile/specials/test_var.py`,
`tests/compile/specials/test_resolution_model.py`

## compile/define

**Symbol:** `compile/define`

**Syntax** (Scheme's shape):

- Function: `(define (NAME FORMAL ...) BODY ...)`
- Value: `(define NAME EXPR)`, `(define NAME :: TYPE EXPR)` (or `type: TYPE`)
- Declaration: `(define NAME)`, `(define NAME :: TYPE)` (or `type: TYPE`)

A pair in the name position means a function; a symbol takes the
`compile/var` arms. `(define [a b] x)` is therefore a function `a` of `b`
returning `x`, not an unpacking binding -- use `define-values` or `var` for
that. The pair must be headed by a symbol, or `SpecialError` is raised.

**Use-case:** The Scheme layer's binding form. Kept as a special so it compiles
without the bootstrap (specials test harness, `_define_syntax.ki` before any
macro exists).

**Behaviour:** For the function arm, declares `NAME`, compiles
`(function NAME [FORMAL ...] BODY ...)`, emits `VAR_STORE`, then CONST None.
Recursive calls use the binding after `VAR_STORE`, not an inner closure
self-ref. The symbol arms behave as `compile/var`.

**Examples:**

```scheme
(define x)
(define y 99)
(define z :: int 2)

(define (double x) (* x 2))
(define (fact n)
  (cond [(== n 0) 1]
        [else: (* n (fact (- n 1)))]))
```

**Tests:** `tests/compile/specials/test_define.py`

**Implementation:** `koskari/compile/specials/variables.special_define`

## compile/define-global

**Symbol:** `compile/define-global`

**Syntax:** Same arms as `compile/define`: `(define-global (NAME FORMAL ...) BODY ...)`,
`(define-global NAME [EXPR])`, and the `::` / `type:` variants.

**Behaviour:** As `compile/define`, binding at the module: the function arm
calls `request_global(NAME)` and stores the `compile/function` value there; the
symbol arms behave as `compile/global`.

**Examples:**

```scheme
(define-global x 1)
(define-global (inc n) (+ n 1))
```

**Tests:** `tests/compile/specials/test_define.py`,
`tests/compile/specials/test_resolution_model.py`

**Implementation:** `koskari/compile/specials/variables.special_define_global`

## compile/define-syntax

**Not a compiler special.** User-facing **`(define-syntax NAME TRANSFORMER)`** is
expanded by the **`compile/define-syntax`** **macro** in
`koskari/bootstrap/_define_syntax.ki` (there is no registered `@special` for
`compile/define-syntax`). The macro rewrites to **`(global compile/NAME …)`** with a
transformer whose head is **`syntax-rules`**, **`macro-rules`**, **`syntax-match`**,
**`macro-match`**, **`special-rules`**, or **`special-match`**. Those specs are
lowered by **`compile/syntax-rules`**, **`compile/macro-rules`**,
**`compile/syntax-match`**, **`compile/macro-match`**, **`compile/special-rules`**,
and **`compile/special-match`** (below).

**Typical surface form:** **`(define-syntax NAME (syntax-rules (LIT ...) ((PATTERN) TEMPLATE) ...))`**
— the macro expands that to **`(global compile/NAME (syntax-rules NAME …))`**,
the spec carrying **`NAME`** as its first argument. **`syntax`** is the same at
module top level and a body-scoped compiler overlay inside a body (see
[MACROS.md](MACROS.md) § compile/syntax). Block syntax via the default
block layout and `layout/syntax-rules` produces the same shape; see
[LAYOUTS.md](LAYOUTS.md).

**Implementation:** `koskari/bootstrap/_define_syntax.ki` (macro definition).

**See also:** [MACROS.md](MACROS.md) — **compile/define-syntax (macro)**;
[MATCHER.md](MATCHER.md) — matcher syntax, composites, and hygiene tables;
[language/unified-matcher-transformer-model.md](language/unified-matcher-transformer-model.md)
(**RULE** vs **MATCH** pattern languages; unified matcher IR, transformer
pipeline, and post-expand hygiene/unbox for `define-syntax`, `macro-rules`, and
specials).


## compile/syntax-rules

**Symbol:** `compile/syntax-rules`

**Syntax:** `(syntax-rules NAME LITERALS RULE ...)`

**Use-case:** Lower a **`syntax-rules`**-style transformer spec to a
**`build-syntax-rules`** call form (for recompilation). The built transformer is
the **value** of that expression; bind it with **`(compile/define NAME …)`**.

**Behaviour:** Parses literals and implicit-pattern rules, builds a
`SyntaxRulesTransformer`, emits **`(build-syntax-rules NAME TAGGED)`**.

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_syntax_rules`

**Tests:** `tests/compile/specials/test_define_syntax.py`

**See also:** [MATCHER.md](MATCHER.md) — **`compile/syntax-rules`** hygiene
patterns (`DEFINE`, `BIND` for literals, `REST` for rules).


## compile/macro-rules

**Symbol:** `compile/macro-rules`

**Syntax:** `(macro-rules NAME LITERALS RULE ...)`

**Use-case:** Lower a **`macro-rules`**-style transformer spec to a
**`build-macro-rules`** call form. Bind the result with **`compile/define`**.

**Behaviour:** Parses literals and implicit-pattern macro rules, emits
**`build-macro-rules`** with serialized pattern matchers and per-rule lambdas.

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_macro_rules`

**Tests:** `tests/compile/specials/test_define_syntax.py`


## compile/syntax-match

**Symbol:** `compile/syntax-match`

**Syntax:** `(syntax-match NAME (PATTERN TEMPLATE) ...)`

**Use-case:** **MATCH**-dialect pattern rules (same emission path as
**`compile/syntax-rules`**: **`build-syntax-rules`**).

**Behaviour:** Each rule row is **`(PATTERN TEMPLATE)`** where **`PATTERN`** is
lowered by **`parse_explicit_rule_pattern`** in `koskari/syntax.py` (explicit
matcher declarations such as **`(VALUE x)`**, **`(REPEAT … elem: …)`**, keyword
options on registered matchers, etc.). See
**[language/unified-matcher-transformer-model.md](language/unified-matcher-transformer-model.md)**
and **[MATCHER.md](MATCHER.md)** (`parse_explicit_rule_pattern`, surface heads).

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_syntax_match`

**Tests:** `tests/compile/specials/test_define_syntax.py`


## compile/macro-match

**Symbol:** `compile/macro-match`

**Syntax:** `(macro-match NAME (PATTERN BODY ...) ...)`

**Use-case:** **MATCH**-dialect procedural rules (same emission shape as
**`compile/macro-rules`**: **`build-macro-rules`**).

**Behaviour:** Each rule row is **`(PATTERN BODY …)`**; **`PATTERN`** is passed to
**`parse_explicit_rule_pattern`**. Per-rule **`compile/lambda`** formals are
**`matcher_slot_names(pattern_matcher)`** in consume order (see
`koskari/matcher/` and [MATCHER.md](MATCHER.md)). Macro procedures are invoked
with **keyword** arguments from the match result (`koskari/syntax.py`:
**`MacroRule.expand`**).

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_macro_match`

**Tests:** `tests/compile/specials/test_define_syntax.py`


## compile/special-rules

**Symbol:** `compile/special-rules`

**Syntax:** `(special-rules NAME LITERALS RULE ...)`

**Use-case:** Lower a **`special-rules`**-style transformer spec to a
**`build-special-rules`** call form. Rule procedures are **compiler-aware**:
each rule’s lambda is built with formals **`(COMPILER TC pattern-vars …)`** —
the **`COMPILER`** and **`tc`** slots correspond to the pattern column breakout
(see behaviour). Bind the result with **`compile/define`**.

**Behaviour:** Like **`compile/macro-rules`**, but each rule’s pattern column must
be **`(compiler-formal pattern [tc-formal])`**: the first subform names the
compiler parameter, the second is a nested **RULE** pattern (lowered with
**`parse_rule_pattern`**), and the optional third names the tail-call formal
(defaults to a fresh **`gensym`**). Per-rule **`compile/lambda`** formals are
**`compiler-formal`**, **`tc-formal`**, then pattern variables from the inner
RULE pattern (same ordering as **`compile/macro-rules`** for implicit patterns).
The literal set includes the macro **`NAME`** automatically (as for other
rule-based transformers). The built transformer’s **`compile_impl`** passes
**`compiler`** and **`tc`** into the winning rule and returns the handler's
result as the compile product, with no marking (see **`SpecialTransform`**
in **`koskari/syntax.py`**).

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_special_rules`

**Tests:** `tests/compile/specials/test_define_syntax.py`


## compile/special-match

**Symbol:** `compile/special-match`

**Syntax:** `(special-match NAME (PATTERN BODY ...) ...)`

**Use-case:** **MATCH**-dialect special rules (same **`build-special-rules`**
lowering as **`compile/special-rules`**, with an empty literals tuple — same
overall shape as **`compile/macro-match`**). Rule bodies receive **`compiler`**,
**`tc`**, and matcher slots, as for **`compile/special-rules`**.

**Behaviour:** Each rule’s pattern column must be **`(compiler-formal pattern [tc-formal])`**;
the inner **`pattern`** is lowered by **`parse_explicit_rule_pattern`** (explicit
MATCH syntax). If that inner pattern is a bare symbol, it is wrapped as
**`(REST sym)`** before parsing (same convenience as **`compile/macro-match`**).
Emits **`build-special-rules`** with **`()`** for the serialized literals tuple.

**Implementation:** `koskari/compile/specials/syntax.py` —
`special_compile_special_match`

**Tests:** `tests/compile/specials/test_define_syntax.py`


## compile/build-class

**Symbol:** `compile/build-class`

**Syntax:** `(build-class NAME (SUPERS) BODY ...)`

- **NAME**: symbol — used for the Python class `__name__` (and the BUILD_CLASS
  position tuple); **not** a compile-time binding target for this special
- **SUPERS**: list of superclass expressions and optional `meta: Metaclass` keyword
- **BODY**: forms compiled in sequence inside the CollectorNamespace (e.g.
  `var` and `def` for class attributes and methods)

**Use-case:** The class builder. Create a Koskari class via
PUSH_COLLECT/POP_COLLECT/BUILD_CLASS and run the body in a CollectorNamespace.
The **value of the form** is the new class object (default metaclass is plain
`type`; use `meta: MyMeta` in SUPERS for a custom metaclass). The **`class`**
binding macro, **`(class NAME SUPERS BODY ...)`**, expands to
**`(var NAME (build-class NAME SUPERS BODY ...))`** (see
[MACROS.md](MACROS.md) § compile/class). There is no `compile/class` special.

**Behaviour:** Builds a position tuple `(name, bases)` or
`(name, bases, metaclass)` with BUILD_ARGS, opens a collector namespace
(PUSH_COLLECT / POP_COLLECT around the body), compiles **BODY** with
`helper_begin`, then emits **BUILD_CLASS**. The body scope declares
**`__class__`**, which the builder fills once the class exists, so `(super)` in
a method names the defining class. Unless the body already declares
them, the compiler stores **`__qualname__`** as **NAME** (CPython-style,
scope-only; nested `Outer.Inner` would need a future nesting stack) and
**`__module__`** from the compiling **`Module.__name__`**, falling back to
**`compiler.name`**, and skips **`__module__`** injection when no non-empty
string is found. A
leading string in **BODY** is stripped as the class
`__doc__` when `__doc__` is not already declared (same pattern as functions).
Typed **`var`** declarations in the body are collected into
**`__annotations__`** unless the body declares it.
The collect scope uses a stack block so body expression results (e.g. `None`
from `var`) do not reach **BUILD_CLASS**. The class object is left on
the stack as the expression result. This special does **not** emit `declare_var`
or `VAR_STORE` for **NAME** itself (only for injected `__doc__` /
`__qualname__` / `__module__` / `__annotations__` when applicable).

**Examples:**

```scheme
;; Expression value is the class
(var C (build-class C ()))

;; Class with attribute
(var C
  (build-class C ()
    (var x 42)))

;; Class with superclass (object is available from bootstrap)
(build-class C (object)
  (var x 1))

;; Custom metaclass, bound through the class macro
(class C (Base meta: MyMeta)
  (var x 1))
```

**Implementation:** `koskari/compile/specials/class_.special_build_class`

**Tests:** `tests/compile/specials/test_class.py`,
`tests/compile/specials/test_var.py`

## compile/delq

**Symbol:** `compile/delq`

**Syntax:** `(delq SYM)`

**Use-case:** Delete the binding named SYM from the current scope. The form
evaluates to None.

**Behaviour:** Requests the variable name, emits VAR_CLEAR, then pushes CONST
None.

**Examples:**

```scheme
(delq temp)
```

## compile/takeq

**Symbol:** `compile/takeq`

**Syntax:** `(takeq SYM)`

**Use-case:** Return the value of binding SYM and clear the slot. Unlike
`compile/delq`, errors when the binding is empty. Used to return an accumulator
and drop a gensym reference (e.g. `list-each` ends with `(takeq col)`).

**Behaviour:** `request_var`, emit VAR_TAKE (may lower to FAST_TAKE). No CONST
None tail; the form value is the taken value.

**Examples:**

```scheme
(takeq col)
```

**Tests:** `tests/compile/specials/test_take_specials.py`

## compile/attr

**Symbol:** `compile/attr`

**Syntax:** `(attr OBJ SYM)`

**Use-case:** Load the attribute named SYM from OBJ (getattr). The value is
pushed on the stack.

**Behaviour:** Compiles OBJ, then emits ATTR with the attribute name (string).

**Examples:**

```scheme
(attr obj "value")
(attr thing count)
```

## compile/del-attr

**Symbol:** `compile/del-attr`

**Syntax:** `(del-attr OBJ SYM)`

**Use-case:** Delete the attribute named SYM on OBJ. The form evaluates to None.

**Behaviour:** Compiles OBJ, emits ATTR_CLEAR, then pushes CONST None.

**Examples:**

```scheme
(del-attr obj x)
```

## compile/take-attr

**Symbol:** `compile/take-attr`

**Syntax:** `(take-attr OBJ SYM)`

**Use-case:** Get the attribute named SYM on OBJ, delete it, and return the
value.

**Behaviour:** Compiles OBJ, emits ATTR_TAKE or VAR_ATTR_TAKE when OBJ is a
symbol. Pushes the removed value (no CONST None).

**Examples:**

```scheme
(take-attr obj x)
```

## compile/set-attr

**Symbol:** `compile/set-attr`

**Syntax:** `(set-attr OBJ SYM VAL)`

**Use-case:** Set the attribute named SYM on OBJ to the value of VAL. The form
evaluates to None.

**Behaviour:** Compiles OBJ, compiles VAL, emits ATTR_STORE with the attribute
name, then pushes CONST None.

**Examples:**

```scheme
(set-attr obj "value" 42)
```

## compile/ref-attr

**Symbol:** `compile/ref-attr`

**Syntax:** `(ref-attr OBJ SYM)`

**Use-case:** Yield a mutable reference (AttributeRef) to the attribute named
SYM on OBJ. The reference can be deref'd or stored into.

**Behaviour:** Compiles OBJ, then emits ATTR_REF with the attribute name.

**Examples:**

```scheme
(ref-attr obj count)
```

## compile/item

**Symbol:** `compile/item`

**Syntax:** `(item OBJ KEY)`

**Use-case:** Load the item at key KEY from OBJ (subscript/getitem).

**Behaviour:** Compiles OBJ, then KEY, then emits ITEM, and the compress
pipeline folds a symbol OBJ and a constant or symbol KEY into the row
that names them (ITEM_CONST, ITEM_VAR, VAR_ITEM_CONST, VAR_ITEM_VAR, and
their FAST twins in a function body). When OBJ is a symbol and KEY is
neither a constant nor a symbol, the key compiles to the stack and the
special emits VAR_ITEM, which names the object, since no fold reaches
an object load behind a computed key. A named object or key is fetched
when the row runs.

**Examples:**

```scheme
(item vec 0)
(item tbl (call compute-key))
```

## compile/ref-item

**Symbol:** `compile/ref-item`

**Syntax:** `(ref-item OBJ KEY)`

**Use-case:** Yield a mutable reference (ItemRef) to the item at KEY in OBJ.

**Behaviour:** Like compile/item but emits ITEM_REF, folded and shaped
the same way (ITEM_CONST_REF, VAR_ITEM_VAR_REF, VAR_ITEM_REF, and so on).

**Examples:**

```scheme
(ref-item lst i)
```

## compile/deref

**Symbol:** `compile/deref`

**Syntax:** `(deref EXPR)`

**Use-case:** Dereference a mutable reference. Compiles EXPR (which must produce
a Ref on the stack), then emits the DEREF opcode to call `ref.deref()` and push
the result. The `*identifier` reader atom expands to `(compile/deref identifier)`.
The runtime `deref` builtin remains available for higher-order use (e.g.
`(map deref refs)`).

**Behaviour:** Compiles EXPR, emits KOS_OP_DEREF. Fast path; avoids a full call.

**Examples:**

```scheme
(deref r)   ; compiles expr for r, emits DEREF
*r                  ; reader: (deref r)
(deref r)           ; runtime call; use when passing deref as first-class fn
```

## compile/del-item

**Symbol:** `compile/del-item`

**Syntax:** `(del-item OBJ KEY)`

**Use-case:** Delete the item at KEY in OBJ. The form evaluates to None.

**Behaviour:** Compiles OBJ, then KEY, then emits ITEM_CLEAR, folded and
shaped as compile/item is (ITEM_CONST_CLEAR, VAR_ITEM_VAR_CLEAR,
VAR_ITEM_CLEAR, and so on). Then CONST None.

**Examples:**

```scheme
(del-item d "key")
```

## compile/take-item

**Symbol:** `compile/take-item`

**Syntax:** `(take-item OBJ KEY)`

**Use-case:** Get the item at KEY in OBJ, delete it, and return the value.

**Behaviour:** Compiles OBJ, then KEY, then emits ITEM_TAKE, folded and
shaped as compile/item is (ITEM_CONST_TAKE, VAR_ITEM_VAR_TAKE,
VAR_ITEM_TAKE, and so on).

**Examples:**

```scheme
(take-item d "key")
```

## compile/set-item

**Symbol:** `compile/set-item`

**Syntax:** `(set-item OBJ KEY VAL)`

**Use-case:** Set the item at KEY in OBJ to VAL. The form evaluates to None.

**Behaviour:** When KEY and VAL are both feeders (a constant or a
symbol), compiles OBJ, KEY, VAL and emits ITEM_STORE; the compress
pipeline folds the feeders ahead of the row, the value, then the key,
then a symbol OBJ, into the row that names them. Otherwise the special
names what a fold could not reach: a symbol OBJ under a computed KEY
compiles the key and VAL to the stack and emits VAR_ITEM_STORE; a
computed VAL behind a symbol OBJ or a feeder KEY compiles a compound
OBJ and VAL to the stack and emits VAR_ITEM_VAR_STORE,
VAR_ITEM_CONST_STORE, ITEM_VAR_STORE, or ITEM_CONST_STORE. A named
object or key is fetched when the row runs, after every stack operand.
Then CONST None.

**Examples:**

```scheme
(set-item vec 0 99)
```

## compile/quote

**Symbol:** `compile/quote`

**Syntax:** `(quote FORM)`

**Use-case:** Prevent evaluation; FORM is produced as a literal value. For
atoms, a single CONST is emitted. For non-nil lists, the form is rewritten to
(compile/cons (compile/quote e1) (compile/quote e2) ...) and that form is
compiled so each element is quoted and combined via the CONS opcode.

**Behaviour:** One argument required. If FORM is a non-nil pair, rewrite with
`requote` to a list of quoted elements (using compile/cons and compile/quote), set
position on the result, and return that pair so the compiler re-dispatches and
compiles it. Otherwise emit CONST FORM.

**Examples:**

```scheme
(quote 42)
(quote x)
(quote (a b c))
```

## compile/quasiquote

**Symbol:** `compile/quasiquote`

**Syntax:** ``EXPR` (reader shorthand) or `(quasiquote EXPR)`

**Use-case:** Quasi-quotation: construct a pair structure at compile time with
selected sub-expressions evaluated at runtime. Inside the body, `,EXPR`
(unquote) splices a single evaluated value, and `,@EXPR` (unquote-splicing)
flattens a list into the surrounding list.

**Reader shorthands:**

- ``EXPR` → `(quasiquote EXPR)`
- `,EXPR` → `(unquote EXPR)` (only valid inside a quasiquote body)
- `,@EXPR` → `(unquote-splicing EXPR)` (only valid inside a quasiquote body)
- ``HEAD: BODY` → `layout/quasiquote`, lowering to `(compile/quasiquote (:#block: ...))`

**Behaviour:** One argument required. The compiler walks the expression
recursively at a nesting *level* (starting at 0):

- **Atoms and constants** (symbols, keywords, numbers, nil): emitted as `CONST`.
- `**(compile/unquote INNER)`** at level 0: `INNER` is compiled normally
(evaluated at runtime); its result becomes that position's value.
- `**(compile/unquote INNER)**` at level > 0: the unquote form is reconstructed
literally as a pair — `CONST compile/unquote`, recurse on INNER at level − 1,
`PROPER 2`.
- `**(compile/quasiquote INNER)**` at any level: reconstructed literally at
level + 1.
- **Proper lists**: walked element by element. Consecutive non-splice elements
are accumulated into *segments*:
  - If no `unquote-splicing` site is present anywhere in the list, each segment
  is emitted individually with `PROPER n`.
  - If any splice is present, constant-only segments are folded into a single
  `CONST (e0, e1, ...)` tuple (which `PAIR_SPLICE` accepts natively); mixed
  segments use `PROPER n`. Each splice site compiles its inner expression
  directly (must produce an iterable pair or nil). A splice with code still
  to run after it (a non-constant element, another splice, or a non-constant
  dotted tail) is followed at once by a one-segment `PAIR_SPLICE`, which
  settles it into a proper list, so the list is evaluated left to right. A
  tuple would not do: a pair is spliced cell by cell, not by Python's
  iteration of it. All segments and splices are then combined with
  `PAIR_SPLICE count`.
- **Dotted (improper) pairs**: like a proper list but the non-nil tail is emitted
after all elements and the whole thing is closed with `CONS count+1` (the tail
is explicit). Splice in dotted-tail position raises `SpecialError`.

**Nesting:** Each additional ``` increments the level; each `,` decrements
it. At level > 0, unquote forms are data, not escapes.

**Note on dotted tails with unquote:** `(a . ,x)` is parsed by the reader as the
three-element proper list `(a compile/unquote x)` (because `(a . (unquote x))`
collapses to a proper list). Only atomic tails produce genuine improper pairs
(e.g. ``(a . 42)` or ``(a . b)`).

**Opcodes emitted:** `CONST`, `PROPER`, `CONS`, `PAIR_SPLICE` (see OPCODES.md §5.1).

**Examples:**

```scheme
;; Atom: just a constant
`42           ; → 42
`foo          ; → symbol foo

;; Proper list — compiles to PROPER 3
`(a b c)      ; → (a b c)

;; Unquote — x is evaluated at runtime
`(a ,x b)     ; → (a <value of x> b)

;; Unquote-splicing — items is spliced in
`(a ,@items b) ; → (a item0 item1 ... b)

;; Dotted pair with atom tail
`(a . 42)     ; → (a . 42)

;; Nested quasiquote — inner unquote is NOT evaluated at outer level
``(a ,(+ 1 2)) ; → (quasiquote (a (unquote (+ 1 2))))
```

**Implementation:** `koskari/compile/specials/quasiquote.py`

**Tests:** `tests/compile/specials/test_quasiquote.py`

## compile/quote-syntax

**Symbol:** `compile/quote-syntax`

**Syntax:** `#'FORM` (reader shorthand) or `(quote-syntax FORM)`

**Use-case:** Quote FORM as `compile/quote` does, keeping the marks on its
symbols. `define-syntax` quotes a transformer's patterns and templates this
way, so a template a macro-generating macro introduced keeps the outer
expansion's marks and its references resolve to what that expansion bound.
Outside a template it is the same as `quote`.

**Behaviour:** One argument required. A non-nil pair is rewritten with
`requote` to a list of `quote-syntax` elements combined with `compile/cons`;
any other datum is emitted as `CONST` as it is.

**Implementation:** `koskari/compile/specials/pairs.py`

**Tests:** `tests/compile/specials/test_marked_forms.py`

## compile/quasiquote-syntax

**Symbol:** `compile/quasiquote-syntax`

**Syntax:** `` #`EXPR `` (reader shorthand) or `(quasiquote-syntax EXPR)`

**Use-case:** Build a form as `compile/quasiquote` does, keeping the marks
on the symbols it emits as constants. A procedural macro that a template
defines builds its output this way: the symbols the outer template wrote
carry the outer expansion's marks, and a plain backtick would project them
away.

**Behaviour:** Identical to `compile/quasiquote` except that a gensym is
emitted as itself instead of its base. `unquote` and `unquote-splicing`
sites are the same.

**Implementation:** `koskari/compile/specials/quasiquote.py`

**Tests:** `tests/compile/specials/test_marked_forms.py`

The block forms `'HEAD: BODY`, `` `HEAD: BODY ``, `#'HEAD: BODY`, and
`` #`HEAD: BODY `` are layouts, not specials: see
[LAYOUTS.md § layout/quote, layout/quasiquote, and their syntax forms](LAYOUTS.md#layoutquote-layoutquasiquote-and-their-syntax-forms).

## compile/unquote

**Symbol:** `compile/unquote`

**Syntax:** `,EXPR` (reader shorthand) or `(unquote EXPR)`

**Use-case:** Escape from quasi-quotation. Only valid inside a
`compile/quasiquote` body; at the active nesting level (level 0) the argument
is compiled and evaluated normally, and its result is inserted at that position.

**Behaviour:** When called as a top-level special form (outside quasiquote),
raises `SpecialError`. Inside quasiquote, this form is handled directly by the
`compile/quasiquote` compiler and never reaches the `compile/unquote` handler.

**Examples:**

```scheme
`(a ,x b)    ; x is evaluated
`(a ,(+ 1 2) b)  ; (+ 1 2) is evaluated, giving 3
```

## compile/unquote-splicing

**Symbol:** `compile/unquote-splicing`

**Syntax:** `,@EXPR` (reader shorthand) or `(unquote-splicing EXPR)`

**Use-case:** Splice a list into a quasi-quoted list. Only valid in list
(element) position inside a `compile/quasiquote` body; the argument must
evaluate to a pair list or nil at runtime, and its elements are inserted
into the surrounding list.

**Behaviour:** When called as a top-level special form (outside quasiquote),
raises `SpecialError`. When the enclosing list is being compiled, splice sites
are detected by the quasiquote compiler and compiled directly; the spliced
value is pushed onto the stack as a `PAIR_SPLICE` argument. Not valid in the
cdr (dotted tail) position of an improper list; the quasiquote compiler raises
`SpecialError` if a splice form appears there.

**Examples:**

```scheme
`(a ,@items b)   ; items (a list) is spliced in between a and b
`(,@xs ,@ys)     ; two lists concatenated
```

## compile/car

**Symbol:** `compile/car`

**Syntax:** `(car EXPR)`

**Use-case:** Compile code that evaluates EXPR (must produce a pair), then
pushes the car of that pair. One argument.

**Behaviour:** Compile EXPR, then emit **CAR 1**. At runtime, CAR applies car
once per unit of arg (see [OPCODES §5.1](OPCODES.md#kos_op_car)). If a popped
value is not a pair or is nil, TypeError is raised. Consecutive **CAR**
instructions may be merged by the compiler **compress** pass into one **CAR**
with the sum of their counts (same for **CDR**).

**Example:**

```scheme
(car (cons 1 nil))   ; → 1
```

## compile/cdr

**Symbol:** `compile/cdr`

**Syntax:** `(cdr EXPR)`

**Use-case:** Compile code that evaluates EXPR (must produce a pair), then
pushes the cdr of that pair. One argument.

**Behaviour:** Compile EXPR, then emit **CDR 1**. At runtime, CDR applies cdr
once per unit of arg (see [OPCODES §5.1](OPCODES.md#kos_op_cdr)). If a popped
value is not a pair or is nil, TypeError is raised. Consecutive **CDR**
instructions may be merged by the compiler **compress** pass into one **CDR**
with the sum of their counts (same for **CAR**).

**Example:**

```scheme
(cdr (cons 1 (cons 2 nil)))   ; → (2 . nil)
```

## compile/#list

**Symbol:** `compile/#list`

**Syntax:** `(#list EXPR ...)`

**Surface syntax:** `(#list EXPR ...)` and reader `#[ ... ]` (see
[SYNTAX.md](SYNTAX.md)). The compiler resolves `#list` to `compile/#list` via
`find_compiled`.

**Use-case:** Build a Python `list` from evaluated elements. Replaces the
bootstrap `build_list` fastcall on the compile path for `#list` forms.

**Behaviour:** Read the body with `gather_parameters`. A keyword / `**:`
argument defers to the runtime builtin via `(compile/call #list . BODY)`.
Otherwise the positional / `*:` elements are grouped by
`partition_collection_runs` (classifying constants via `const_only_expr`) into
constant runs, dynamic-expression runs, and `*:` splats, and the list is seeded
fresh then accumulated in place:

- **All-constant body** → single **BUILD_LIST_CONST** (pooled tuple → fresh
  list).
- **Short mixed body** (at most `SMALL_LIST` = 4 elements, constants and
  expressions, no `*:`) → each element pushed, then one **BUILD_LIST n**.
  No list exists until that instruction.
- **Seed** (first chunk): const run → **BUILD_LIST_CONST**; dynamic run of k →
  **BUILD_LIST k**; `*:` splat → **BUILD_LIST 0** + iterable +
  **BUILD_LIST_EXTEND**.
- **Tail** chunks: const run length ≥ 2 → **BUILD_LIST_EXTEND_CONST**; const
  run length 1 → **BUILD_LIST_APPEND_CONST**; dynamic run of k →
  **BUILD_LIST_APPEND k**; `*:` splat → iterable + **BUILD_LIST_EXTEND**.

**BUILD_LIST_APPEND** and **BUILD_LIST_EXTEND** copy a list that another
stack also holds before joining onto it, so a continuation captured inside a
literal builds a list of its own on each application.

Empty body emits **BUILD_LIST 0**. Each evaluation produces a new list; a list
is never placed in the constant pool. See
[archive/const-collection-squashing.md](archive/const-collection-squashing.md).

**Examples:**

```scheme
(#list)              ; → []
(#list 1 2 3)        ; → [1, 2, 3]  (single BUILD_LIST_CONST)
(#list x y)          ; → [x, y] with dynamic elements
(#list 1 x 2)        ; → [1, x, 2] mixed const/dynamic runs
(#list 1 2 *: xs)    ; → [1, 2, *xs] splat via BUILD_LIST_EXTEND
```

**Implementation:** `koskari/compile/specials/collections.py`

**Tests:** `tests/compile/specials/test_collections.py`

## compile/#list-append

**Symbol:** `compile/#list-append`

**Syntax:**

- `(#list-append SYM EXPR)`
- `(#list-append LIST_EXPR EXPR)`

**Surface syntax:** `(#list-append SYM EXPR)` or `(#list-append LIST EXPR)`.

**Use-case:** Append the value of EXPR to a list binding or to a list value on
the stack. Used by macros such as `list-each` (`(#list-append col item)`).

**Behaviour:**

- **Symbol binding:** `request_for_write` on SYM; compile EXPR; emit
  **VAR_LIST_APPEND** (may lower to **FAST_LIST_APPEND**); push **CONST None**
  (form value is `None`).
- **List expression:** compile LIST_EXPR, then EXPR; emit **OBJECT_APPEND**
  (mutates the list in place; pops both), then **CONST None** (form value is
  `None`).

**Examples:**

```scheme
(begin
  (setq col (#list))
  (#list-append col 9)
  col)                 ; → [9]

(#list-append xs.items 2)    ; → None; xs.items gains 2
```

**Implementation:** `koskari/compile/specials/collections.py`

**Tests:** `tests/compile/specials/test_collections.py`

## compile/#tuple

**Symbol:** `compile/#tuple`

**Syntax:** `(#tuple EXPR ...)`

**Surface syntax:** `(#tuple EXPR ...)` and reader `#( ... )` (see
[SYNTAX.md](SYNTAX.md)).

**Use-case:** Build a Python `tuple` from evaluated elements on the compile
path. Replaces the bootstrap `build_tuple` fastcall for `#tuple` forms.

**Behaviour:** Read the body with `gather_parameters`. A keyword / `**:`
argument defers to the runtime builtin via `(compile/call #tuple . BODY)`.
Otherwise the positional / `*:` elements are grouped by
`partition_collection_runs` into constant runs, dynamic-expression runs, and
`*:` splats, and each chunk emits one stack sequence: const run → **CONST**
(pooled tuple); dynamic run of k → **BUILD_ARGS k**; `*:` splat → the iterable
itself, followed by **COMBINE_ARGS 1** when a dynamic run or another splat
comes after it, so the splat is iterated where it is written and the elements
are evaluated left to right. A single const or dynamic chunk stands alone; otherwise (multiple
chunks, or a lone splat) **COMBINE_ARGS** over the chunk count concatenates them
into one fresh tuple. So an all-constant body is a single **CONST**, and a lone
splat still combines (count 1) to copy the iterable into a new tuple rather than
alias it. Empty body emits **BUILD_ARGS 0**. See
[archive/const-collection-squashing.md](archive/const-collection-squashing.md).

**Examples:**

```scheme
(#tuple)             ; → ()
(#tuple 1 2 3)       ; → (1, 2, 3)  (single CONST)
(#tuple x y)         ; → (x, y) with dynamic elements
(#tuple 1 x 2)       ; → (1, x, 2) mixed runs via COMBINE_ARGS
(#tuple 1 2 *: xs)   ; → (1, 2, *xs) splat via COMBINE_ARGS
```

**Implementation:** `koskari/compile/specials/collections.py`

**Tests:** reader `#(` lowering in `tests/reader/test_parse.py`; compile special
coverage in `tests/compile/specials/test_collections.py`.

## compile/#values

**Symbol:** `compile/#values`

**Syntax:** `(#values ARG ...)`

**Use-case:** Build a `values` object from the arguments of a call without
reading the name `values`, so the form means the same in a scope that
declares that name. `compile/return` and `compile/yield` expand to it for a
keyword or `**:` argument.

**Behaviour:** The arguments are those of a call: positionals, `NAME: VALUE`
keywords, `*:` and `**:`, evaluated left to right through the call
emitter's rows with no callee. With no splat the values are pushed and
**BUILD_VALUES** builds the object from the positional count and the pooled
names tuple. With a `*:` or `**:` the positionals are built into a tuple
(**BUILD_ARGS**, **COMBINE_ARGS**) and the keywords into a dict
(**BUILD_KWDS_NAMES**, **COMBINE_KWDS**), and **BUILD_VALUES_STAR** takes
both. The `values` class is neither read from the namespace nor pooled as a
constant.

**Examples:**

```scheme
(#values)                        ; → (values)
(#values "pizza" drink: "beer")  ; → (values "pizza" drink: "beer")
(#values "pizza" *: more)        ; BUILD_VALUES_STAR over a tuple
(#values a: 1 **: extra)         ; BUILD_VALUES_STAR over a dict
```

**Implementation:** `koskari/compile/specials/collections.py`

**Tests:** `tests/compile/specials/test_values_special.py`

## compile/cons

**Symbol:** `compile/cons`

**Syntax:** `(cons EXPR1 EXPR2 ... EXPR_TAIL)`

**Use-case:** Variadic pair construction. Equivalent to (cons EXPR1 (cons EXPR2
(... (cons EXPR_TAIL) ...))). At least one argument (the tail).

**Behaviour:** Compile each expression in order (stack bottom = first element,
top = tail). Emit CONS with arg = number of expressions. VM builds the chain
via KosPair_ConsFromPtr(TailPtr(block, count), count), then Drop(count) and
push result. count 0 pushes nil.

**Example:**

```scheme
(cons 1 2 nil)                    ; → (1 . (2 . nil))
(cons (quote a) (quote (b c)) nil)  ; → (a b c)
```

## Object operator specials

The forms in this section all map directly to `OBJECT_*` opcodes. They are
implemented in `koskari/compile/specials/object.py` and tested in
`tests/compile/specials/test_object_specials.py`.

### Constant folding

Reducible (COUNT) operators apply left-to-right constant folding: consecutive
leading arguments that compile to a single `CONST` are folded together using
the corresponding Python operator before any code is emitted. Folding stops at
the first non-constant argument to preserve dunder dispatch semantics. A
result past CPython's AST-optimizer caps (an int over 128 bits, a str over
4096 characters, a sequence over 256 elements) is left to the runtime
operator rather than pooled.

```scheme
(+ 1 2 a)   ; → CONST 3, VAR a, OBJECT_OPERAND ADD x2
(+ 1 2)     ; → CONST 3  (fully folded; no operator)
(+ a 1 2)   ; → VAR a, CONST 1, CONST 2, OBJECT_OPERAND ADD x3  (no fold)
```

Compress then fuses the operand loads into the operator (`OBJECT_OPERAND_FAST`, `CONST2`).

`compile/**` takes a base, an exponent and an optional modulus, as
Python's three-argument `pow`; any other count raises `TypeError` at run
time. It never folds, and neither do `compile/instance?` and
`compile/subclass?`.

---

### Comparison interface

All comparison specials require at least 2 arguments and emit
`OBJECT_COMPARE` carrying the selector and the operand count.

Primary symbols and aliases (see `koskari/compile/specials/object.py`):

- Equality: **`compile/==`**, alias **`compile/equal?`**
- Inequality: **`compile/!=`**, alias **`compile/not-equal?`**
- Ordering: **`compile/<`**, **`compile/<=`**, **`compile/>`**, **`compile/>=`**
  with aliases **`compile/lt?`**, **`compile/le?`**, **`compile/gt?`**, **`compile/ge?`**


| Special          | Opcode              | Chained Python semantics |
| ---------------- | ------------------- | ------------------------ |
| `(== A B ...)`   | `OBJECT_COMPARE EQ` | `A == B == ...`          |
| `(!= A B ...)`   | `OBJECT_COMPARE NE` | `A != B != ...`          |
| `(< A B ...)`    | `OBJECT_COMPARE LT` | `A < B < ...`            |
| `(<= A B ...)`   | `OBJECT_COMPARE LE` | `A <= B <= ...`          |
| `(> A B ...)`    | `OBJECT_COMPARE GT` | `A > B > ...`            |
| `(>= A B ...)`   | `OBJECT_COMPARE GE` | `A >= B >= ...`          |


Examples:

```scheme
(< 0 1 2 3)      ; true  => (and (< 0 1) (< 1 2) (< 2 3))
(<= 1 2 2 4)     ; true
(== 5 5 7 5)     ; false
```


---

### Predicate interface

**Binary (exactly 2 args):**


| Special                    | Opcode                  | Python                   |
| -------------------------- | ----------------------- | ------------------------ |
| `(in ITEM COLLECTION)`     | `OBJECT_COMPARE IN`     | `ITEM in COLLECTION`     |
| `(not-in ITEM COLLECTION)` | `OBJECT_COMPARE NOT_IN` | `ITEM not in COLLECTION` |
| `(is A B)`                 | `OBJECT_COMPARE IS`     | `A is B`                 |
| `(is-not A B)`             | `OBJECT_COMPARE IS_NOT` | `A is not B`             |


**Type checks (a subject and one or more types):**

```scheme
(instance? OBJ TYPE ...)
(subclass? CLS BASE ...)
```

The subject is tested against each operand after it and the first
match holds. A tuple operand is opened one level and each item tested;
a tuple inside it raises `TypeError`. A `#tuple` literal of one or more
plain elements is spliced into the operands at compile time, so no
tuple is built; an empty literal, a literal with a keyword or splat,
and every other operand are pushed as written. Each special emits
`OBJECT_COMPARE` with its selector and the full count; in condition
position the instruction fuses into `CHECK_COMPARE`, which reduces
through the same chain as the value form. The runtime `instance?` and
`subclass?` are the C operator exports with the same operands.


| Special               | Opcode                            |
| --------------------- | --------------------------------- |
| `compile/instance?`   | `OBJECT_COMPARE` (`IS_INSTANCE`)  |
| `compile/subclass?`   | `OBJECT_COMPARE` (`IS_SUBCLASS`)  |


---

### Numeric interface — variadic (COUNT, constant folding)

These accept one or more arguments. The opcode arg is the total number of
values on the stack after any constant folding.


| Special                       | Opcode                   | Python fold         |
| ----------------------------- | ------------------------ | ------------------- |
| `(+ A ...)`           | `OBJECT_ADD`             | `operator.add`      |
| `(- A ...)`           | `OBJECT_SUBTRACT`        | `operator.sub`      |
| `(* A ...)`           | `OBJECT_MULTIPLY`        | `operator.mul`      |
| `(** BASE EXP [MOD])` | `OBJECT_POWER`           | no fold             |
| `(& A ...)`           | `OBJECT_BIT_AND`         | `operator.and_`     |
| `(| A ...)`           | `OBJECT_BIT_OR`          | `operator.or_`      |
| `(^ A ...)`           | `OBJECT_BIT_XOR`         | `operator.xor`      |
| `(// A ...)`          | `OBJECT_FLOOR_DIVIDE`    | `operator.floordiv` |
| `(/ A ...)`           | `OBJECT_TRUE_DIVIDE`     | `operator.truediv`  |
| `(@ A ...)`           | `OBJECT_MATRIX_MULTIPLY` | `operator.matmul`   |


---

### Numeric interface — binary (NOARG, exactly 2 args)

These always require exactly 2 arguments. The C handler ignores the opcode
arg for `BIT_LEFT`, `BIT_RIGHT`, but `MODULO` and `DIVMOD` require arg=2.


| Special                | Opcode             | Python         |
| ---------------------- | ------------------ | -------------- |
| `(% A B)`      | `OBJECT_MODULO`    | `A % B`        |
| `(<< A B)`     | `OBJECT_BIT_LEFT`  | `A << B`       |
| `(>> A B)`     | `OBJECT_BIT_RIGHT` | `A >> B`       |
| `(divmod A B)` | `OBJECT_DIVMOD`    | `divmod(A, B)` |


---

### General object interface — unary (NOARG, exactly 1 arg)

Each requires exactly one argument.


| Special                      | Opcode                                   | Python                     |
| ---------------------------- | ---------------------------------------- | -------------------------- |
| `(not OBJ)`          | `OBJECT_NOT`                             | `not OBJ`                  |
| `(repr OBJ)`         | `OBJECT_REPR`                            | `repr(OBJ)`                |
| `(truth OBJ)`        | `OBJECT_TRUTH`                           | `bool(OBJ)`                |
| `(iter OBJ)`         | `OBJECT_ITER`                            | uniform `iter`/`aiter`     |
| `(iter-next IT)`     | `OBJECT_NEXT`                            | `next(IT)`, either protocol |
| `(iter-next IT DEFAULT)` | `OBJECT_NEXT`                        | `next(IT, DEFAULT)`        |
| `(next IT [DEFAULT])` | `OBJECT_NEXT`                           | another name for `iter-next` |
| `(iter-close IT)`    | `OBJECT_CLOSE`                           | `IT.close()` / `await IT.aclose()`, either protocol |
| `(~ OBJ)`            | `OBJECT_BIT_INVERT`                      | `~OBJ`                     |
| `(str OBJ ...)`      | `OBJECT_STR`                             | `str(OBJ)` / f-string join |
| `(format OBJ)`       | `OBJECT_FORMAT`                          | `format(OBJ)`              |
| `(format OBJ RULES)` | `OBJECT_FORMAT` or `OBJECT_FORMAT_CONST` | `format(OBJ, RULES)`       |
| `(len OBJ)`          | `OBJECT_LEN`                             | `len(OBJ)`                 |
| `(type OBJ)`         | `OBJECT_TYPE`                            | `type(OBJ)`                |
| `(dir OBJ)`          | `OBJECT_DIR`                             | `dir(OBJ)`                 |
| `(vars OBJ)`         | `OBJECT_VARS`                            | `vars(OBJ)`                |

`(vars)` with no operand emits `LOCALS`; see **compile/vars (zero operands)**.


### Iteration verbs

`iter`, `iter-next`, `iter-send`, `iter-throw` and `iter-close` are
the iteration protocol. Each is generic over a Koskari provider (a
generator, a transform), a Python sync iterator and a Python async
iterator, with any wait awaited in place.

| Special                   | Opcode         | Python                                        |
| ------------------------- | -------------- | --------------------------------------------- |
| `(iter-send IT VALUE)`    | `OBJECT_SEND`  | `IT.send(VALUE)` / `await IT.asend(VALUE)`    |
| `(iter-throw IT EXC)`     | `OBJECT_THROW` | `IT.throw(EXC)` / `await IT.athrow(EXC)`      |

`compile/iter-next` is bound under both names, `compile/iter-next` and
`compile/next`; its `Syntax` reports itself as `iter-next`. The default
may also be given as `default: DEFAULT`.
`iter-send` and `iter-throw` are strictly binary and `iter-close`
strictly unary. `iter-send` takes no default: its end raises
StopIteration carrying the iterator's return value. `iter-throw`
takes one exception, an instance or a class.

Each name is also bound as a native function (`koskari.lib.iter_next`
and its siblings), so the verb as a value makes the same request from
a native frame; `next` as a value is `iter-next`.


Note: `compile/str` is variadic (COUNT) at the C level — it uses
`KosOperator_BuildStr` / `obj_op_reducing` — useful for f-string style
multi-part concatenation. The compile-time special accepts one or more
arguments.

`compile/format` lowering matrix:

- `(format OBJ)`:
  - constant `OBJ` -> folds to `CONST` string via compile-time `format`
  - non-constant `OBJ` -> emits `OBJECT_FORMAT` with arg=1
- `(format OBJ RULES)`:
  - constant-normalized `RULES` (string or `(compile/quote SYMBOL)`) and
  constant `OBJ` -> folds to `CONST` string via compile-time `format`
  - constant-normalized `RULES` and non-constant `OBJ` -> emits
  `OBJECT_FORMAT_CONST`
  - dynamic `RULES` -> emits `OBJECT_FORMAT` with arg=2

Quoted-symbol convenience: `(compile/quote foo)` in RULES position is treated
as constant `"foo"` for lowering/folding decisions.

**Tests:** `tests/compile/specials/test_object_specials.py`

---

## compile/call/cc

**Symbol:** `compile/call/cc`

**Syntax:** `(call/cc FN)`

**Use-case:** Undelimited call-with-current-continuation (Scheme-like). Captures
the current continuation at the call site, wraps it in a `Continuation` object,
and immediately calls `FN` with that continuation as its sole argument. When the
continuation is invoked with a value, control returns to the point just after the
`compile/call/cc` form with that value. If `FN` returns normally without invoking
the continuation, the return value of `FN` becomes the value of the form.

**Behaviour:** Emits `PUSH_CC` (opens a CC block), compiles `FN`, emits
`CAPTURE_CC` (captures the continuation and pushes it), emits `CALL 1` (calls
`FN` with the continuation), then `POP_CC` (closes the CC block on normal
return). The continuation may be invoked from within the same eval context
(direct apply) or from Python code in a frame above the owning eval loop
(upwards apply via `KoskariContinuationApply`). Cross-context invocation from
a different eval context triggers the segmented-transfer path.

**Examples:**

```scheme
;; Capture and immediately invoke: returns 42
(call/cc
  (lambda [k]
    (call k 42)))

;; Escape continuation: short-circuit a computation
(call/cc
  (lambda [escape]
    (begin
      (call do-setup)
      (call escape "early-exit")
      (call do-cleanup))))
```

**Tests:** `tests/compile/specials/test_call_cc.py`

## compile/let/cc

**Symbol:** `compile/let/cc`

**Syntax:** `(let/cc K BODY ...)`

**Use-case:** Koskari-specific undelimited continuation capture. Pushes a new
child namespace, captures the current continuation and binds it to the name `K`
inside that namespace, then evaluates the body forms sequentially. If the
continuation bound to `K` is invoked later, control resumes just after the
`compile/let/cc` form with the supplied value. This is the idiomatic way to
name a continuation for later use without wrapping the body in a lambda.

**Behaviour:** Emits `PUSH_CC`, then opens a `child_namespace` that declares
`K` as a local. Inside the namespace: `CAPTURE_CC` captures the continuation
and pushes it; `VAR_STORE K` binds it to the declared name; the body is
compiled with `helper_begin`. Finally `POP_CC` closes the CC block outside the
namespace. `K` is not visible after the `compile/let/cc` form.

**Examples:**

```scheme
;; Bind escape continuation k, use it inside the body
(let/cc k
  (begin
    (call do-step-one)
    (call k "done")
    (call never-reached)))
```

**Tests:** `tests/compile/specials/test_call_cc.py`

## compile/capture/cc

**Symbol:** `compile/capture/cc`

**Syntax:** `(capture/cc K BODY ...)`

**Use-case:** Lowest-level undelimited continuation capture. Like
`compile/let/cc` but binds `K` in the **current** (ambient) namespace rather
than a fresh child namespace, so `K` remains accessible after the form's CC
block closes. Useful when the continuation needs to outlive the block or be
visible in a scope that already contains `K`.

**Behaviour:** Emits `PUSH_CC`, then `CAPTURE_CC` (captures and pushes the
continuation), `VAR_STORE K` (stores into the current namespace's slot for
`K`), the body via `helper_begin`, and finally `POP_CC`.

**Examples:**

```scheme
;; Capture into ambient namespace; k accessible later
(capture/cc k
  (begin
    (call do-work k)
    (call k 0)))
```

**Tests:** `tests/compile/specials/test_call_cc.py`

## compile/reset

**Symbol:** `compile/reset`

**Syntax:** `(reset BODY ...)`

**Use-case:** Establish a prompt delimiter for delimited continuations
(`compile/shift`, `compile/abort`). The body runs with a prompt on the
dynamic chain under it; a `compile/shift` in the body, or in a function it
calls, captures the continuation up to this prompt.

**Behaviour:** `helper_reset_body` compiles `BODY` as an aside (JARGON.md)
through `Fragment.aside` with no names of its own: the body is compiled
with `helper_begin` in the enclosing fragment's scope and closed by
`RETURN 1`. Nothing of it is emitted into the enclosing fragment, which
gets one `RESET` instruction, an EXTRA row of the tag count 0 (the
default tag) and the aside. The aside rides in that field as an `Aside`
until the enclosing code completes, when it is built as a Code over the
enclosing scope's NamespaceSpec. At run time
RESET pushes the prompt and a frame above it that runs the aside over the
live namespace; the body's return ends the prompt and is the form's value.

The body runs in a frame of its own: `return` in it returns from the body
and gives the reset its value; `break` and `continue` reach only loops
opened inside it. Its names are the enclosing function's: a `var` in it is
visible after the form. A `yield` written in the body is a `SpecialError`
at compile time.

**Examples:**

```scheme
;; (reset (+ 1 (shift k (k 5)))) => 6
(reset
  (call +
    1
    (shift k (call k 5))))
```

**Tests:** `tests/compile/specials/test_reset_shift.py`,
`tests/reproducers/test_reset_frame.py`,
`tests/reproducers/test_break_across_reset.py`

## compile/shift

**Symbol:** `compile/shift`

**Syntax:** `(shift K BODY ...)`

**Use-case:** Capture the current delimited continuation up to the nearest
`compile/reset` prompt, abort to that prompt, and run the handler `BODY`
there with `K` bound to the continuation. The handler's value is the
reset's. `K` is a `DelimitedContinuation` that cannot be called from
Python (only from within a Koskari eval loop, through CALL).

**Behaviour:** `helper_handler` compiles the handler as an aside that owns
one name, `K`: `Fragment.aside` opens a resolution scope declaring `K`,
and every other name the handler declares is moved to the enclosing
fragment and reached from the handler as a closure name. The aside is
a `VAR_STORE K`, the handler and `RETURN 1`, built as a Code over its
own NamespaceSpec (local
`K`, closures the enclosing names it uses). One `SHIFT` instruction
is emitted, an EXTRA row of the tag count 0 (the default tag) and the
aside, in an ASIDE_NS field.

At run time SHIFT captures the continuation -- whole frames from the shift
down to the prompt, the reset's body frame included, with the shift's own
frame standing at the instruction after the SHIFT -- and aborts to the
prompt. The nodes the abort leaves are kept as the continuation's template
instead of being cloned and freed. A node carrying `KOS_DYN_CAP_WINDS`
runs its leave (a dyn-wind after segment, a dyn-with exit, a parameterize
restore), and a plain `with`, `try` or `finally` leaves without running
anything of its own. The prompt stays, and a frame that runs the aside is
attached above it over a namespace built from the spec, with the
continuation pushed on its stack for the `VAR_STORE`. The handler is
outside the region's extents: a `try` in the region does not catch its
raises, and a `parameterize` in the region is not bound for it. Each call
of `K` attaches a fresh copy of the captured frames, prompt included, on
the caller, enters the copy's extents outermost first, and returns the
copy's value to the caller as a call does. A copy of an except body the
shift was written in is handling its exception again.

The handler runs in a frame of its own: `return` in it returns from the
handler and gives the reset its value; `break` and `continue` reach only
loops opened inside it. `K` is the handler's own name, a new one for each
run of the handler, and is not visible in the enclosing scope, so the
continuation is not held by the enclosing function's namespace. Every
other name is the enclosing function's: a `var` in the handler is visible
after the form. A `yield` written in the handler is a `SpecialError` at
compile time. A `shift` in the handler finds the same prompt.

**Examples:**

```scheme
;; Capture k; invoke immediately
(reset
  (shift k
    (call k "value")))
```

**Tests:** `tests/compile/specials/test_reset_shift.py`,
`tests/reproducers/test_shift_abort_first.py`,
`tests/reproducers/test_shift_thunk.py`,
`tests/reproducers/test_shift_in_regions.py`

## compile/abort

**Symbol:** `compile/abort`

**Syntax:** `(abort BODY ...)`

**Use-case:** Leave everything up to the nearest `compile/reset` prompt and
give the reset a value, capturing nothing: a `compile/shift` whose
continuation would go unused.

**Behaviour:** `helper_handler` with no `K` compiles the handler as an
aside with no names of its own, as a reset's body is, and emits one
`ABORT` instruction, an EXTRA row of the tag count 0 and the aside.
At run time ABORT finds the prompt, leaves every node above it as a shift's
abort does, and runs the aside in a frame above the prompt over the
namespace live at the ABORT, which is revealed first since the frame that
owns it is released. The handler's return ends the prompt and is the
reset's value.

The handler's names are all the enclosing function's. `return`, `break`,
`continue` and `yield` in it follow the rules of a shift's handler.

**Examples:**

```scheme
;; the rest of the region is discarded => 5
(reset (call + 1 (abort 5)))
```

**Tests:** `tests/reproducers/test_abort.py`

## compile/reset-at

**Symbol:** `compile/reset-at`

**Syntax:** `(reset-at TAG BODY ...)`

**Use-case:** Establish a prompt delimiter carrying `TAG`, for a
`compile/shift-at` or `compile/abort-at` seeking the same tag.

**Behaviour:** Compiles `TAG`, then the body as `compile/reset` does, and
emits `RESET` with tag count 1 (the tag is popped from the stack). A tag is
any object, matched by identity. `None` is the
default tag: `(reset-at None BODY ...)` is `(reset BODY ...)`. `gensym`
makes a tag no other code can name.

**Examples:**

```scheme
(let [[t (gensym "t")]]
  (reset-at t (+ 1 (shift-at t k (call k 5)))))
```

**Tests:** `tests/compile/specials/test_reset_shift.py`,
`tests/reproducers/test_reset_at_layout.py`

## compile/shift-at

**Symbol:** `compile/shift-at`

**Syntax:** `(shift-at TAG K BODY ...)`

**Use-case:** `compile/shift` with the delimiter chosen by tag: capture up to
the nearest `compile/reset-at` carrying `TAG`.

**Behaviour:** Compiles `TAG`, then the handler as `compile/shift` does, and
emits `SHIFT` with tag count 1 (the tag is popped before the capture and is
not among the captured operands). Prompts of other tags between the shift and its prompt are
crossed and become part of the continuation. The capture failure
`KoskariPromptNotFound` carries the tag sought as `tag`. Everything else is
as `compile/shift`.

**Examples:**

```scheme
;; k is (lambda [v] (reset-at a (+ 100 (reset-at b (+ 10 v))))) => 111
(let [[a (gensym "a")] [b (gensym "b")]]
  (reset-at a
    (+ 100 (reset-at b (+ 10 (shift-at a k (call k 1)))))))
```

**Tests:** `tests/compile/specials/test_reset_shift.py`,
`tests/reproducers/test_reset_at_layout.py`

## compile/abort-at

**Symbol:** `compile/abort-at`

**Syntax:** `(abort-at TAG BODY ...)`

**Use-case:** `compile/abort` with the delimiter chosen by tag.

**Behaviour:** Compiles `TAG`, then the handler as `compile/abort` does, and
emits `ABORT` with tag count 1. Prompts of other tags between the abort and
its prompt are left with the rest of the region. Everything else is as
`compile/abort`.

**Examples:**

```scheme
;; the inner reset is left with the rest of the region => 7
(let [[a (gensym "a")]]
  (reset-at a (+ 100 (reset (+ 10 (abort-at a 7))))))
```

**Tests:** `tests/reproducers/test_abort.py`

## import

**Symbol:** `import`

**Syntax:**

- Plain: `(import MODULE)` — bind the root package
- Member: `(import [MODULE as: BIND])` — bind BIND to the leaf module
- Relative: `(import .MODULE)`, `(import ..MODULE)` (leading dots)

`MODULE` is an unquoted symbol whose printed name is the module name; leading
dots indicate a relative import (`level = number of dots`).

**Use-case:** Import a module and bind it in the current namespace, mirroring
Python's `import` statement.

- **Plain dotted import binds the root**, Python-style: `(import foo.bar)`
  binds `foo`, with `foo.bar` reachable as an attribute. The whole dotted
  chain is imported.
- **The bracketed member form binds the leaf**: `(import [foo.bar as: fbar])`
  binds `fbar` to the `foo.bar` submodule. The member uses the same
  `[TARGET as: BIND]` grammar as `import-from`.
- **Relative imports are always leaf-style.** `(import .foo)` binds the leaf
  `foo`. A bare relative import (dots only, no name) requires the member form
  and starts at two dots — a single lone dot is the reader's dotted-pair
  marker and is not expressible in list syntax; `from . import x` is spelled
  `(import .x)`.

Inline `as:` (`(import foo as: bar)`) is **not** supported; use the bracketed
member form.

**Opcodes emitted:** a single `IMPORT` (row `(name, level, leaf_flag,
bind_name)`) then `CONST None` (statement result). The opcode imports the
module and stores its own binding; there is no separate `VAR_BIND`.

**Implementation:** `koskari/compile/specials/imports.py` — `special_import`

**Examples:**

```scheme
;; Plain dotted import — binds 'foo' (root); foo.bar reachable
(import foo.bar)

;; Simple import — binds 'os'
(import os)

;; Member form — binds 'osp' to the leaf os.path
(import [os.path as: osp])

;; Relative import (one dot) — binds leaf 'sibling'
(import .sibling)

;; Two-dot relative import — binds leaf 'parent'
(import ..parent)
```

**Tests:** `tests/compile/specials/test_import.py`

## import-from

**Symbol:** `import-from`

**Syntax:**

- `(import-from MODULE NAME ...)` — import named attributes from MODULE
- `(import-from MODULE [NAME as: BIND] ...)` — with per-name renames
- `(import-from .MODULE NAME ...)` — relative module, named attributes
- Mix of plain symbols and `[NAME as: BIND]` forms is allowed.

`MODULE` is an unquoted symbol (same leading-dot convention as `import`).
Each `NAME` is a symbol used as both the attribute name and the binding name
unless a `[NAME as: BIND]` member overrides the binding.

**Use-case:** Import specific names from a module into the current namespace.
Mirrors Python's `from MODULE import NAME [as BIND], ...`.

**Behaviour:** Emit a single `IMPORT_FROM` (row `(name, level, attr_names,
bind_names)` with the two parallel tuples) then `CONST None`. The opcode
imports the leaf module and binds every member itself; there is no module on
the stack and no compensating POP. A member that is a not-yet-imported
submodule is imported on demand (CPython's `from pkg import sub` fallback).

**Implementation:** `koskari/compile/specials/imports.py` —
`special_import_from`

**Examples:**

```scheme
;; Single name from absolute module
(import-from os path)

;; Multiple names
(import-from os path sep getcwd)

;; With a rename
(import-from os [path as: osp] sep)

;; From relative module
(import-from .util helper format)

;; Relative with rename
(import-from .util [helper as: h])
```

**Tests:** `tests/compile/specials/test_import.py`

## import-all-from

**Symbol:** `import-all-from`

**Syntax:** `(import-all-from MODULE)`

`MODULE` follows the same dotted-name and relative-import rules as `import`.
No member list, no rename, no mixing with named imports.

**Use-case:** Bulk-bind a module's public names, mirroring Python's
`from MODULE import *`. Name selection follows CPython: the module's `__all__`
when defined (a sequence of strings; a non-string entry is a `TypeError`),
otherwise every `dir(MODULE)` name that does not start with an underscore.
Existing bindings are overwritten.

**Restriction:** module top level only. Inside a function, lambda, `let`, or
class body the compiler raises `SpecialError` ("import-all-from is only
allowed at module level"), matching Python 3.

**Opcodes emitted:** a single `IMPORT_STAR` (row `(name, level, 0, 0)`) then
`CONST None`.

**Implementation:** `koskari/compile/specials/imports.py` —
`special_import_all_from`

**Examples:**

```scheme
;; Bind all public names of os.path
(import-all-from os.path)

;; From a relative package
(import-all-from .util)
```

## use

**Symbol:** `compile/use`

**Syntax:** `(use MODULE)`, `(use MODULE STEM ...)`,
`(use MODULE [STEM as: BIND] ...)`

`MODULE` follows the same dotted-name and relative-import rules as `import`.
Each `STEM` names a feature; a `[STEM as: BIND]` member renames the whole
family.

**Use-case:** The koskari-native import. A stem imports every facet of a
feature together -- the runtime binding, `compile/stem`, `layout/stem` --
each bound under the bind stem with the same prefix. A stem written with a
facet prefix is literal. On a module with no facet keys each stem behaves
exactly as an `import-from` member, submodule fallback included, so `use`
degrades to Python semantics on Python modules.

**Behaviour:** With stems, emit a single `IMPORT_USE` (row `(name, level,
stems, binds)` with the two parallel tuples) then `CONST None`; the opcode
derives each stem's candidate set itself, tolerates per-facet misses, and
raises a directed `ImportError` naming the spellings tried when a stem
resolves nothing. With no stems, emit `IMPORT_STAR` exactly as
`import-all-from` does -- a koskari module's `declare-exports` names
feature stems, and `__all__` is materialized at end of load
(`koskari.module.materialize_exports`) as the binding keys the stems
resolve to, so the star already carries every feature's facets.

**Restriction:** module top level only, matching `import-all-from`.

**Implementation:** `koskari/compile/specials/imports.py` — `special_use`

**Examples:**

```scheme
;; a feature that is a macro and a runtime value together
(use tacotruck tacos)

;; rename the family
(use tacotruck [tacos as: burritos])

;; everything the module exports
(use tacotruck)

;; exactly one facet
(use tacotruck compile/tacos)
```

**Tests:** `tests/importer/test_use.py`

**Tests:** `tests/compile/specials/test_import.py`,
`tests/lib/opcode/test_import_ops.py`

## compile/apply-fence

**Symbol:** `compile/apply-fence`

**Syntax:** `(apply-fence NAME RAW)` or
`(apply-fence NAME RAW META)`

- **NAME** -- symbol naming the fence format (e.g. `bash`).
- **RAW** -- string holding the fenced body verbatim.
- **META** -- optional keyword plist carrying `filename:`, `line:`, `col:`, and
  `options:` (itself a keyword plist of the opener-line pairs).

**Use-case:** Compile-time expansion of a fenced foreign literal. The reader
recognizes triple-backtick fence syntax and lowers it to this form; the special
resolves a handler, hands it the raw foreign source, and compiles the Koskari
source the handler returns in place of the fence. Rarely written by hand -- the
reader emits it. Design: [archive/fenced-foreign-literal.md](archive/fenced-foreign-literal.md).

**Behaviour:** Source-to-source, parallel to layout expansion. This special
emits no opcodes of its own; the bytecode comes from compiling the form the
handler returns.

1. Resolve `fence/<NAME>` with `find_fence` over `vars(compiler.module)`. A
   bare-name binding resolves only when it is a `Fence`; a
   `fence/`-prefixed binding resolves when it is a `Fence` **or any
   callable**, so a module may define its own fence as a plain function bound
   to `fence/<name>`. An unresolved name raises `SpecialError`
   (`unknown fence: fence/<name>`).
2. Convert META with `meta_plist_to_dict`. The result always carries `name`,
   `filename`, `line`, `col`, and `options`; `compiler.filename` is the
   fallback filename. A malformed plist raises `SpecialError`.
3. Invoke the handler: `handler.read(raw, meta)` for a `Fence`,
   otherwise `demand_call(handler, raw, meta)`.
4. Require the result to be usable as source -- a pair, symbol, keyword, or one
   of `str` / `bytes` / `bool` / `int` / `float` / `complex`. Anything else
   (including `None`) raises `SpecialError`
   (`fence/<name> returned non-source: ...`).
5. `fill_position` the result with the fence's own position, then return
   `apply_layout(result, cvars)` so a handler may emit layout forms in its
   template.

**Built-in handlers:** `fence/bash` only, lowering to `run-process`
(`koskari/fences/`). A JSON fence was prototyped and dropped; which foreign
formats earn a built-in is a case-by-case question, and the durable part of the
design is the mechanism.

**Examples:**

````scheme
;; Source: a triple-backtick fence
```bash
echo hi
```

;; Reader lowers it to
(apply-fence bash "echo hi\n"
  (filename: "job.ki" line: 2 col: 0 options: ()))
````

````scheme
;; Opener-line keyword pairs go into options:
```bash env: prod retries: 3
deploy --now
```

;; =>
(apply-fence bash "deploy --now\n"
  (filename: "job.ki" line: 2 col: 0
   options: (env: prod retries: 3)))
````

**Implementation:** `koskari/compile/specials/fence.py`,
`koskari/fences/helpers.py`

**Tests:** `tests/reader/test_fence.py` (reader lowering, positions, options),
`tests/importer/test_fence.py` (end-to-end expansion through import)

## Other implemented specials

The following specials are implemented but are not given full sections above.
See the cited modules for behaviour and examples.

- **compile/with** -- Context manager local to its body, which continuation
transfers do not run; `(with EXPR BODY ...)`.
Emits `PUSH_WITH` / `POP_WITH`. Implementation:
`koskari/compile/specials/context.py`.
- **compile/dyn-with** -- Context manager that continuation transfers leave
and re-enter; async enter/exit.
Emits `PUSH_DYN_WITH` / `POP_DYN_WITH`. Implementation:
`koskari/compile/specials/context.py`.

## Adding New Specials

When implementing a new special form:

1. Add a handler function in the appropriate module under
  `koskari/compile/specials/` and decorate it with `@special(symbol("name"))`.
   The specials package (`koskari/compile/specials/__init__.py`) imports and
   re-exports all handlers.
2. If the form needs parameter or formals parsing, use `gather_parameters` or
  `gather_formals` from `koskari/compile/helpers.py`; add new helpers there if
   needed. Declare form structure with **`koskari.matcher`** patterns on
   `@special(..., patterns=...)` and choose binders vs capture-only slots per
   [MATCHER.md](MATCHER.md).
3. Add the handler to the import line and `__all__` in
  `koskari/compile/specials/__init__.py`.
4. Add a section to this document: symbol, syntax, use-case, behaviour, and at
  least one simple example.
