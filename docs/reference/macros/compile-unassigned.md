# compile/unassigned?

**Syntax:** `(unassigned? LOCATION)`

**Behaviour:** `unassigned?` is true when the storage location currently
holds no value, and false otherwise. It accepts the target shapes
[`ref`](compile-ref.md) accepts. A declared-but-unstored binding is
unassigned; so is an attribute or subscript that does not exist.

**Examples:**

```koskari
>>> class Bag ():
...   pass
>>> var b (Bag)
>>> (unassigned? b.x)
True
```

```koskari
>>> var slot
>>> (unassigned? slot)
True
```

**See also:** [`ref`](compile-ref.md), [`set!`](compile-set.md),
[`bind!`](compile-bind.md).
