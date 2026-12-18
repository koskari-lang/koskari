# KOS_OP_POP_WITH
- **Style**: NOARG (argument unused in current `opcodes.incl`).
- **Behaviour:** Store the body value on the node; call exit with no exception; await what it returns if that is awaitable; pop the owned segment and the node; push the stored body value. What exit returned is never left on the stack. When an exception leaves the body, exit is called with it: a truthy result swallows the exception, `None` is pushed, and execution goes on at the instruction after POP_WITH; otherwise the exception is raised again.
- **Invariants:** Top of chain must be KOS_DYN_WITH. With-expression value is the body's value, or `None` when exit swallowed an exception; exit return is used only for swallow logic and is never the value seen by RETURN.
