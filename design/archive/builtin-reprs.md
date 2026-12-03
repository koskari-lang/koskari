# Koskari Design: builtin names, `help` and `print` at the prompt

## Status

Implemented, archived 2026-12-01. What was built differs from the
text below in four places:

- `print` is a demand defined in `koskari/bootstrap/basics.ki`. Python
  code can call it or take it as a callback; a file whose `write`
  waits is refused with `KoskariSyncViolation`.
- `print` is bound only once `basics.ki` loads; the earlier bootstrap
  sources have `py-print` alone.
- `(print (cons "a" 1 nil))` writes `("a" 1)`; a pair's own `str`
  quotes its strings.
- Classes are not renamed. `Syntax` and `LayoutHandler` gained a repr
  instead: `<koskari syntax cond>`, `<koskari layout if>`.

## Problem

Three things print badly in a session:

```
>>> help
<function make_bootstrap.<locals>._kos_help at 0x7f5681f2f880>
```

- `help` is bound to a closure, so the prompt shows the closure's
  qualified name instead of how to use it.
- Every Python function among the builtins shows its `__qualname__`,
  which is its Python definition name (`is_nil` for `nil?`,
  `getattr_star` for `getattr*`) and, for a nested definition, the
  enclosing function too.
- `print` is Python's. It converts with `str`, and `object.__str__`
  calls `repr`, so a list, tuple or dict prints its Koskari elements
  in Python form where the prompt's own echo uses `kos_repr`.

## Builtin names

`koskari.builtins` is assembled from the bootstrap sources combined.
One pass over that assembly renames each binding Koskari owns to the
name it is bound under and sets its `__module__` to
`koskari.builtins`. Each kind keeps its own repr form, so the kind
stays visible:

| Kind | Change | Repr after |
|---|---|---|
| Python function | `__name__`, `__qualname__`, `__module__` | `<function nil? at 0x...>` |
| Koskari function | `__module__`; the name where it differs from the binding | `<koskari function 'name' at 0x...>` |
| Builtin (C) function | none; its name is read-only from Python | `<built-in function car>` |

- An object bound under two names (`==` and `equal?`) takes the first.
- Objects Koskari does not own are left alone: `len`,
  `operator.is_`, the exception classes.
- A C function bound under a different name (`set-car` is `setcar`)
  keeps its C name unless its method table entry is renamed.
- A function pickles by reference through `__module__` and its
  qualified name. After the pass each renamed function must resolve as
  an attribute of `koskari.builtins`; a test covers the round trip.

Open: which classes among the builtins accept a `__module__`
assignment. A static C type refuses it.

## `help`

The closure in `koskari/bootstrap/__init__.py` becomes an instance of
a small callable class. Calling it imports `koskari.help` on first use
as the closure does today. Its `__kos_repr__` returns the instruction
text:

```
>>> help
Use (help name) for help on name, or (help) for help on help itself
```

Python's `repr` of the object stays ordinary. Bare `help` at the
prompt evaluates to this binding, not to the `help` syntax.

## `print`

A Koskari function defined in the bootstrap shadows Python's, which
stays bound as `py-print` beside `py-repr`. Python's `print` stays
bound through the early bootstrap sources and is rebound once `def`
and keyword formals are available.

Written in Koskari, the call to `file.write` flattens when `write` is
a Koskari function, and an awaitable result is awaited in place.

Signature as Python's: `sep:`, `end:`, `file:`, `flush:`.

Each argument converts by one test:

- `type(obj).__str__ is object.__str__` -- `kos_repr`
- otherwise -- `str`

`kos_repr` does its own registry walk, then `__kos_repr__`, then
`repr`, so `print` consults no registry and checks no types.

| Argument | Result |
|---|---|
| `"foo"` | `foo` -- `str` has its own `__str__` |
| `b"foo"` | `b'foo'` -- as Python |
| an exception | its message |
| `["foo" 'a]` | `kos_repr` of the list; nested strings quoted |
| `(cons "a" 1 nil)` | `(a 1)` -- `pair_str` renders elements with `str` |
| a function, `help` | `kos_repr` |

A type with both `__str__` and `__kos_repr__` prints through
`__str__`: pair, bracket pair, nil, symbol, keyword in `koskari/lib`.

## Order of work

1. `help`
2. Builtin names
3. `print`

`print` is the only one that changes program output. Test
expectations, corpus records and documentation examples that print
containers of Koskari values change with it, in its own commit.

## Related

[repr-detail.md](../api/repr-detail.md) -- identity and detail levels of
`kos_repr`.
