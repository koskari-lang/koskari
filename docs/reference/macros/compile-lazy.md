# compile/lazy
**Symbol:** `compile/lazy`

**Syntax:** `lazy` is a prefix over an import form. The names the import
would bind are bound at once, and the import itself runs the first time
one of them is read.

- Module: `(lazy import MODULE)`, with every shape
  [`import`](../specials/import.md) takes
- Members: `(lazy import-from MODULE NAME ...)`, with every shape
  [`import-from`](../specials/import-from.md) takes

`import` and `import-from` are literals in this position. Any other
form after `lazy`, [`import-all-from`](../specials/import-all-from.md)
included, matches no rule and raises `SyntaxMatchError`: the names a
star import binds are not known until it runs.

**Use-case:** Keep a costly or rarely needed import out of a module's
load. A command-line program that imports a large library for one
subcommand pays for it only when that subcommand runs.

**Behaviour:** Each name the import form would bind is declared in the
current scope and bound to a memoized reference. The first read of the
name runs the import and keeps the result; every later read returns it
without importing again. `lazy import-from` defers each member on its
own, so reading one name does not resolve the others, though the first
of them to be read imports the module they share.

The bound name is the one the import form itself would bind: the root
of a dotted name, the leaf of a relative name, or the `as:` name of a
member.

An import that fails raises at the first read of the name, not at the
`lazy` form, and the next read tries again. Storing to a lazy name
with `set!` raises, as for any memoized binding.

`lazy` works in any scope, a function body included. The form's value
is `None`.

**Examples:**

```koskari
lazy import json
lazy import [os.path as: osp]
lazy import-from collections OrderedDict [namedtuple as: nt]

def dump [value]:
  ;; json is imported here, on the first call
  json.dumps value
```

A lazy name behaves like the form in its comment:

```koskari
(lazy import json)
;; like
;; (var json)
;; (bind! json (memoized (lambda [] (import json) json)))
```

**See also:** [import](../specials/import.md),
[import-from](../specials/import-from.md),
[bind!](compile-bind.md), [ref](compile-ref.md).
