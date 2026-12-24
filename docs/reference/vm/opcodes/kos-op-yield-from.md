# KOS_OP_YIELD_FROM
- **Style**: NOARG.
- **Stack**: Pops TOS, the value to delegate to, and when the delegation ends pushes the delegate's return value. Each value the delegate produces is yielded out of the enclosing generator as that generator's own yield. When the delegate is exhausted, its return value is pushed and execution continues at the next instruction: the `StopIteration` value of a sync delegate or a Koskari generator, and `None` for an async delegate and a delegate that returns nothing.
- **Execution model**: One instruction covers the whole delegation. The generator suspends and resumes inside it as many times as the delegate yields; the PC stays past the instruction throughout. A value sent into the suspended generator is sent to the delegate, an exception thrown into it is thrown into the delegate, and closing the generator closes the delegate: the close is awaited where the delegate has one that awaits, and an error from the delegate's cleanup is raised at the instruction in place of the `GeneratorExit`. Awaits inside an async delegate are awaited in place.
- **Delegate kinds**: any iterator is the delegate as it is: a Koskari iterator or generator, a Python generator, a Python sync or async iterator, or an instance of a class written in Koskari, whose methods run in the evaluator that runs the generator. A callable that is not an iterator is called once with no arguments, and anything else is asked for an iterator through `__aiter__` when it has that and `__iter__` when it does not; the result must be an iterator. A delegate with both protocols is stepped through the async one, and through the sync one on the demand path.
- **Rejected**: Coroutines, Koskari or Python, directly or returned by the callable: `TypeError: coroutine object is not async iterable`. A non-iterable TOS is a `TypeError`. Yielded values are never re-awaited.
- **Implementation**: `koskari/lib/opcode/YIELD_FROM.c`. The delegate is the frame's resume state for the whole delegation; the generator's frame carries no chain node for it.
- **See also:** [compile/yield-from](../../specials/compile-yield-from.md) for the
  special form; [KOS_OP_YIELD](kos-op-yield.md) for single-value yields.
- **Covered by**: `tests/lib/opcode/test_yield_from.py`.

**Example:** Delegate to a sync iterator; each value is yielded out, and `None`, the iterator's return value, is pushed when it exhausts. Pool: 0 = [1, 2, 3].

| index | opcode   | arg | arg view | comment |
|------:|---------|-----|----------|---------|
| 0     | CONST   | 0   | 0 ([1,2,3]) | stack: [..., iterable] |
| 1     | YIELD_FROM | 0 | 0        | delegate; each value yields out; on exhaustion push the return value and continue; stack: [..., None] |
| 2     | RETURN  | 1   | 1        | return the delegate's return value |
