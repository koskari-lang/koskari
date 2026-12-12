# KOS_OP_OBJECT_APPEND

- **Style**: NOARG.
- **Stack**: `[..., list, value] → [...]`. Append value to the list beneath it, in place; pop both. Nothing is pushed. The list is never copied. TypeError when the list slot is not a list.
- **Compiler form:** `compile/#list-append` on a list expression; a symbol binding emits VAR_LIST_APPEND.
