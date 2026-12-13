/*
  This library is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 3 of the License, or
  (at your option) any later version.

  This library is distributed in the hope that it will be useful, but
  WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this library; if not, see <http://www.gnu.org/licenses/>.
*/

/**
   COMBINE_ARGS: arg = count of sequences to combine.
   Stack: [..., t_0, ..., t_{m-1}] -> [..., tuple].
   Concatenate the m sequences (each via iteration) into a single tuple.
   Non-tuple values are converted with PySequence_Tuple when m == 1.
*/

KOS_OP_HANDLER(COMBINE_ARGS) {
  KOS_SYNC_PC(ctx, insn);
  unsigned opa = KosOp_ARG(insn);

  if (opa == 0) {
    PyObject *empty = PyTuple_New(0);
    if (! empty)
      RESULT_RAISE();
    RESULT_STEAL(ctx, empty);
  }

  if (opa == 1) {
    PyObject *const *top = KosContext_StackTailPtr(ctx, 1);
    if (! top)
      RESULT_RAISE();

    if (unlikely(! PyTuple_CheckExact(*top) && ! PyList_CheckExact(*top)
                 && kos_collect_wanted(*top)))
      KOS_COLLECT_OPERAND(ctx, insn, 1, -1, NULL, NULL);

    PyObject *v = KosContext_StackPopRef(ctx);
    if (! v)
      RESULT_RAISE();

    if (! PyTuple_CheckExact(v)) {
      PyObject *s = PySequence_Tuple(v);
      Py_DECREF(v);
      v = s;
    }

    if (! v)
      RESULT_RAISE();

    RESULT_STEAL(ctx, v);
  }

  PyObject *const *vals = KosContext_StackTailPtr(ctx,
                                                 (size_t) opa);
  if (! vals)
    RESULT_RAISE();

  PyObject *built = PyList_New(0);
  if (! built)
    RESULT_RAISE();

  for (unsigned i = 0; i < opa; i++) {
    if (unlikely(! PyTuple_CheckExact(vals[i]) && ! PyList_CheckExact(vals[i])
                 && kos_collect_wanted(vals[i]))) {
      /* the operands before it are settled into the tuple of what
         they gave, this one is collected into a tuple in its slot,
         and the instruction is run again over those */
      /* TODO: the operands read before the collected one are
         deposited back on the stack as a tuple for the second run;
         maybe this can be done without depositing a tuple there */
      int rc = kos_collect_settle_before(ctx, (size_t) opa, (size_t) i,
                                         built);

      Py_DECREF(built);
      if (unlikely(rc < 0))
        RESULT_RAISE();
      KOS_COLLECT_OPERAND(ctx, insn, (Py_ssize_t) (opa - i), -1, NULL, NULL);
    }

    PyObject *nb = PySequence_InPlaceConcat(built, vals[i]);
    Py_DECREF(built);
    if (! nb) {
      KosContext_StackDropNoErr(ctx, (size_t) opa);
      RESULT_RAISE();
    }
    built = nb;
  }

  KosContext_StackDropNoErr(ctx, (size_t) opa);

  PyObject *result = PySequence_Tuple(built);
  Py_DECREF(built);
  if (! result)
    RESULT_RAISE();

  RESULT_STEAL(ctx, result);
}


// The end.
