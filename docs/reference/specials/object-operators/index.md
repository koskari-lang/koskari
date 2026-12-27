# Object operator specials

The operator specials are the forms the compiler emits as a single object
operation rather than a call. Most map to an `OBJECT_*` opcode; the collection
builders at the end of the page emit the `BUILD_*` family instead.

## Constant folding

Reducible (COUNT) operators apply left-to-right constant folding: consecutive
leading arguments that compile to a single `CONST` are folded together using
the corresponding Python operator before any code is emitted. Folding stops at
the first non-constant argument, which preserves dunder dispatch.

```koskari
(+ 1 2 a)   ; -> CONST 3, VAR a, OBJECT_OPERAND (ADD) 2
(+ 1 2)     ; -> CONST 3
(+ a 1 2)   ; -> VAR a, CONST 1, CONST 2, OBJECT_OPERAND (ADD) 3  (no fold)
```

`**`, `instance?`, and `subclass?` never fold.

## Comparison operators

All comparison specials require at least two arguments and emit a COUNT opcode
with the number of operands. Every operand is evaluated once, left to right,
before any comparison runs, as the arguments of a call are. The comparisons
then run pair by pair and stop at the first false one. The result is that
comparison's value, or the last comparison's value when every pair holds, as
Python returns. Unlike Python, `(< 0 n (f n))` calls `f` even when `(< 0 n)` is
false; write `(and (< 0 n) (< n (f n)))` to guard an operand. A comparison
operator may be overloaded by the operands' types, so a chain is treated as one
operation over all its operands rather than a sequence that may be cut short.

| Surface | Alias | Opcode | Chained semantics | Example |
| ------- | ----- | ------ | ----------------- | ------- |
| `==` | `equal?` | `OBJECT_COMPARE` (EQ) | `A == B == ...` | `(== 1 1 1)` -> `True` |
| `!=` | `not-equal?` | `OBJECT_COMPARE` (NE) | `A != B != ...` | `(!= 1 2)` -> `True` |
| `<` | `lt?` | `OBJECT_COMPARE` (LT) | `A < B < ...` | `(< 0 1 2 3)` -> `True` |
| `<=` | `le?` | `OBJECT_COMPARE` (LE) | `A <= B <= ...` | `(<= 1 2 2 4)` -> `True` |
| `>` | `gt?` | `OBJECT_COMPARE` (GT) | `A > B > ...` | `(> 3 2)` -> `True` |
| `>=` | `ge?` | `OBJECT_COMPARE` (GE) | `A >= B >= ...` | `(>= 2 2)` -> `True` |

```koskari
>>> (< 0 1 2 3)
True
>>> (<= 1 2 2 4)
True
>>> (== 5 5 7 5)
False
```

**Also:** operator functions [`==`, `!=`, `<`, `<=`, `>`, `>=`, `equal?`, `not-equal?`, `lt?`, `le?`, `gt?`, `ge?`](../../runtime/operators.md#comparison).

## Membership and identity

These take exactly two operands and also emit `OBJECT_COMPARE`. Each has a
`?`-suffixed alias.

| Form | Alias | Does | Example |
| ---- | ----- | ---- | ------- |
| `in` | `in?` | Membership through `__contains__` | `(in 2 #[1 2 3])` -> `True` |
| `not-in` | `not-in?` | Negated membership | `(not-in 5 #[1 2 3])` -> `True` |
| `is` | `is?` | Identity | `(is None None)` -> `True` |
| `is-not` | `is-not?` | Negated identity | `(is-not 1 2)` -> `True` |

**Also:** operator functions [`in`, `not-in`, `in?`, `not-in?`, `is?`, `is-not?`](../../runtime/operators.md#membership-and-identity).

## Type predicates

`(instance? OBJ TYPE ...)` checks whether OBJ is an instance of any of
the types, and `(subclass? CLS BASE ...)` checks the subclass relation
against any of the bases. An operand may be a tuple of types, opened one
level; a tuple inside a tuple raises `TypeError`. The runtime `instance?`
and `subclass?` take the same operands.

```koskari
>>> (instance? 42 int)
True
>>> (subclass? list object)
True
```

**Also:** functions [`instance?`, `subclass?`](../../runtime/functions.md#predicates).

## Arithmetic and bitwise operators

Each emits `OBJECT_OPERAND` with the matching selector. The reducible forms
take any number of operands and fold left to right. A form with more than
255 operands, or a chained comparison that wide, compiles as a call of the
operator's runtime binding, which folds the same way.

| Form | Does | Example |
| ---- | ---- | ------- |
| `+` | Addition; one operand is unary plus | `(+ 1 2 3)` -> `6` |
| `-` | Subtraction; one operand is negation | `(- 10 3)` -> `7` |
| `*` | Multiplication | `(* 2 3 4)` -> `24` |
| `/` | True division | `(/ 7 2)` -> `3.5` |
| `//` | Floor division | `(// 7 2)` -> `3` |
| `%` | Remainder | `(% 7 2)` -> `1` |
| `**` | Exponentiation, with an optional modulus | `(** 2 10)` -> `1024` |
| `@` | Matrix multiplication through `__matmul__` | `(@ a b)` |
| `&` | Bitwise and | `(& 6 3)` -> `2` |
| `\|` | Bitwise or | `(\| 6 3)` -> `7` |
| `^` | Bitwise exclusive or | `(^ 6 3)` -> `5` |
| `~` | Bitwise inversion, one operand | `(~ 6)` -> `-7` |
| `<<` | Left shift | `(<< 1 4)` -> `16` |
| `>>` | Right shift | `(>> 16 2)` -> `4` |
| `divmod` | Quotient and remainder as a tuple | `(divmod 17 5)` -> `#(3 2)` |

`**` takes a third operand as the modulus:

```koskari
>>> (** 2 10 7)
2
```

**Also:** operator functions [`+`, `-`, `*`, `/`, `//`, `**`, `@`, `&`, `|`, `^`, `<<`, `>>`](../../runtime/operators.md#arithmetic-and-bitwise).

## Unary and inspection operators

| Form | Opcode | Does | Example |
| ---- | ------ | ---- | ------- |
| `not` | `OBJECT_NOT` | Logical negation of truthiness | `(not 0)` -> `True` |
| `truth` | `OBJECT_TRUTH` | The operand's truth value as a bool | `(truth #[])` -> `False` |
| `nil?` | `OBJECT_COMPARE` (IS) | Identity against `nil` | `(nil? nil)` -> `True` |
| `repr` | `OBJECT_REPR` | The `__repr__` string | `(repr "hi")` -> `"\"hi\""` |
| `len` | `OBJECT_LEN` | Length through `__len__` | `(len #[1 2 3])` -> `3` |
| `type` | `OBJECT_TYPE` | The operand's type | `(type 42)` -> `<class 'int'>` |
| `dir` | `OBJECT_DIR` | The attribute name list | `(in "append" (dir #[]))` -> `True` |
| [`vars`](../compile-vars.md) | `OBJECT_VARS`, `LOCALS` | The instance `__dict__`; with no operand, the current namespace | `(vars obj)` -> `#{"x": 1}` |
| `iter` | `OBJECT_ITER` | An iterator over the operand | `(iter #[1 2 3])` |
| `next` | `OBJECT_NEXT` | Another name for [`iter-next`](#iteration-verbs) | `(next it)` -> `1` |

`nil?` is a special, unlike `None?`, which is a
[macro](../../macros/compile-none-and-compile-nil.md).

**Also:** functions [`nil?`](../../runtime/functions.md#predicates), [`repr`](../../runtime/functions.md#conversion-and-display), [`len`, `iter`, `next`](../../runtime/functions.md#iteration), [`dir`, `vars`](../../runtime/functions.md#attributes-and-items); type [`type`](../../runtime/types-and-predicates.md#objects-and-classes).

## Iteration verbs

| Form | Opcode | Does | Example |
| ---- | ------ | ---- | ------- |
| `iter-next` | `OBJECT_NEXT` | The next value from an iterator, with an optional default | `(iter-next it)` -> `1` |
| `iter-send` | `OBJECT_SEND` | The next value, with a value sent in | `(iter-send it 5)` |
| `iter-throw` | `OBJECT_THROW` | Raise an exception inside the iterator; the value it yields in answer | `(iter-throw it (ValueError "no"))` |
| `iter-close` | `OBJECT_CLOSE` | Close the iterator; `None` | `(iter-close it)` |

**Syntax:** `(iter-next ITERATOR [DEFAULT])`,
`(iter-send ITERATOR VALUE)`, `(iter-throw ITERATOR EXCEPTION)`,
`(iter-close ITERATOR)`

With [`iter`](#unary-and-inspection-operators), these are the whole
iteration protocol. Each works on any iterator: a Koskari generator, a
`map`, `filter` or `zip`, a Python iterator or generator, and a Python
async iterator or async generator. A step that has to wait is awaited
where it is made.

An object may answer both protocols: `__iter__` and `__next__` with
`send`, `throw` and `close`, beside `__aiter__` and `__anext__` with
`asend`, `athrow` and `aclose`. `iter`, the verbs and
[`for-each`](../compile-for-each.md) take the async methods of such an
object. On the [demand path](../../../guide/demand-async-and-defer.md#demand-evaluation),
where a step cannot wait, they take the sync methods instead. An object
with only the async methods is stepped through them on either path,
and on the demand path a step of it that has to wait raises
`KoskariSyncViolation`. This differs from Python, whose `next` and
`for` take only the sync methods. An object that has a verb's method
under only the other protocol's name -- `send` beside `__anext__`, or
`aclose` beside `__next__` -- has that one called. A class that
defines these methods
in Koskari is covered in
[Iterators written as classes](../../../guide/demand-async-and-defer.md#iterators-written-as-classes).

- `iter-next` returns **`DEFAULT`** at the end when given, as the
  second argument or as `default:`, and
  otherwise raises `StopIteration`. `next` is the same form.
- `iter-send` makes **`VALUE`** the result of the `yield` the generator
  is waiting at. A **`VALUE`** of `None` is a plain next. At the end it
  raises `StopIteration`, whose `value` is the generator's return
  value. A transform -- `map`, `filter`, `zip`, or one from
  `koskari.itertools` -- takes no value, and like a Python iterator
  that takes no sent value raises `TypeError` for any other
  **`VALUE`**.
- `iter-throw` raises **`EXCEPTION`**, an instance or a class, at that
  `yield`. An iterator with no `throw` or `athrow` gets it raised at
  the form. A transform gets it raised at the form too and stays open,
  except that `GeneratorExit` closes it. A finished iterator raises it
  too.
- `iter-close` raises `GeneratorExit` at that `yield` and waits for the
  cleanup, one that awaits included. A generator that yields in answer
  raises `RuntimeError`, and is closed again when it is let go. A closed
  or unstarted generator runs nothing.
  An iterator with no `close` or `aclose` is left as it is.

Two of these give no sign that the iterator lacked the method.
`iter-close` returns `None` whether or not anything was closed, and
`iter-throw` raises the same exception whether the iterator had no
`throw` or took it and let it through. Both follow Python's
`yield from`, and a list or range iterator has neither method. Each
form raises `TypeError` for an object that is not an iterator.

```koskari
def counter []:
    var total 0
    while True:
        set! total (+ total (yield total))

var it (counter)
(iter-next it)                 ; 0
(iter-send it 5)               ; 5
(iter-send it 2)               ; 7
(iter-close it)                ; None
(iter-next it "closed")        ; "closed"
```

**Also:** functions
[`iter-next`, `iter-send`, `iter-throw`, `iter-close`](../../runtime/functions.md#iteration).

## String conversion and formatting

| Form | Opcode | Does | Example |
| ---- | ------ | ---- | ------- |
| `#str` | `OBJECT_STR` | Variadic `__str__` conversion, concatenated | `(#str 1 2 3)` -> `"123"` |
| `format` | `OBJECT_FORMAT` | Python `format` with an optional spec | `(format 42)` -> `"42"` |

The second argument to `format` is a bare format spec -- the text that would
follow the colon in a Python format string, not a `{...}` template:

```koskari
>>> (format 42 "x")
"2a"
>>> (format 42)
"42"
```

See [`compile/#str`](../compile-str.md) and
[`compile/format`](../compile-format.md).

**Also:** functions [`#str`](../../runtime/functions.md#collection-builders), [`format`](../../runtime/functions.md#conversion-and-display).

## Collection builders

These emit the `BUILD_*` opcodes rather than an `OBJECT_*` one. A literal whose
elements are all constants reduces to a single instruction.

| Form | Does | Example |
| ---- | ---- | ------- |
| `#list` | Build a list; what `#[...]` reads to | `(#list 1 2 3)` -> `#[1 2 3]` |
| `#tuple` | Build a tuple; what `#(...)` reads to | `(#tuple 1 2 3)` -> `#(1 2 3)` |
| `#list-append` | Append to a list binding or list expression; its value is `None` | `(#list-append lst 3)` |
| `#values` | Build a `values` object from positional and keyword arguments | `(#values 1 2 tacos: 3)` -> `(values 1 2 tacos: 3)` |

```koskari
>>> var lst #[1 2]
>>> (#list-append lst 3)
>>> lst
#[1 2 3]
```

**Also:** functions [`#list`, `#tuple`, `#list-append`](../../runtime/functions.md#collection-builders).

### `#values`

**Syntax:** `(#values ARG ...)`

Builds a `values` object. The arguments are those of a call: positional
values, `NAME: VALUE` keywords, `*:` to spread an iterable into the
positionals, and `**:` to spread a mapping into the keywords, in any mix a
call accepts. They are evaluated left to right.

```koskari
>>> (#values "pizza" "beer")
(values "pizza" "beer")
>>> (#values "pizza" drink: "beer")
(values "pizza" drink: "beer")
>>> var more #("beer" "tacos")
>>> (#values "pizza" *: more)
(values "pizza" "beer" "tacos")
>>> var extra (dict side: "salsa")
>>> (#values drink: "beer" **: extra)
(values drink: "beer" side: "salsa")
>>> (#values)
(values)
```

A keyword written twice is refused at compile time. A key that `**:` brings
replaces an earlier keyword of the same name. A `**:` key that is not a
string raises `TypeError: keywords must be strings`.

`#values` is syntax only: it has no value of its own, and nothing a program
declares takes its place. The `values` class is not looked up, so the form
builds a `values` object in a scope that declares a variable named `values`.

[`return`](../compile-return.md) and [`yield`](../compile-yield.md) build
their `values` result through this form.

```koskari
>>> def order [values]:
...   (values "pizza" drink: values)
>>> (order "beer")
(values "pizza" drink: "beer")
```

## In-place update

| Form | Does |
| ---- | ---- |
| [`inplace`](../compile-inplace.md) | Update a variable in place; the special under `incr!` and `decr!` |
| [`inplace-item`](../compile-inplace-item.md) | Update a subscript in place |
| [`inplace-attr`](../compile-inplace-attr.md) | Update an attribute in place |
