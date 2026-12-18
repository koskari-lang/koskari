# KOS_OP_COMBINE_ARGS
- **Style**: COUNT. Arg = count of sequences to combine.
- **Stack**: `[..., t_0, ..., t_{m-1}] → [..., tuple]`. Concatenate the m sequences (each via iteration) into a single tuple. Non-tuple values are converted with PySequence_Tuple when m == 1.
- **Iterators**: an operand whose steps run Koskari code -- a generator, a transform, an async iterator, an instance of a class written in Koskari -- is taken one element at a time in the evaluator that runs the instruction, so a step may suspend the caller. The instruction then runs over the tuple of those elements. Any other iterable is read at once.

