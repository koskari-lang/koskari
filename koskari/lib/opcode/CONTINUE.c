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


/* The continue's result as arg names it: one value popped, none for
   None (NULL), a tuple of several. NULL with an error set on underrun;
   the caller tells the two NULLs apart by arg. */
static inline PyObject *continue_pop_result(KosContext *ctx, unsigned opa) {
  if (likely(opa == 1)) {
    PyObject *result = KosContext_StackPopRef(ctx);
    if (unlikely(! result))
      PyErr_SetString(PyExc_RuntimeError, "CONTINUE pop underrun");
    return result;
  }
  if (opa == 0)
    return NULL;
  {
    PyObject *result = KosContext_StackPopTail(ctx, (size_t) opa);
    if (unlikely(! result))
      PyErr_SetString(PyExc_RuntimeError, "CONTINUE PopTail underrun");
    return result;
  }
}


/**
  CONTINUE: arg = result count (0 = None, 1 = single value, N = tuple of N).
  The innermost enabled LOOP or FOREACH region takes the continue
  (kos_dyn_region_continue), and the handler polls. A region at
  dyn_top is handed it here; anything above the region takes the
  unwind walk, which hands it over once the region is dyn_top. Raises
  RuntimeError if no enabled region is in the frame.
*/
KOS_OP_HANDLER(CONTINUE) {
  KOS_SYNC_PC(ctx, insn);
  KosDynNode *region = KosContext_DYN_TOP(ctx);
  PyObject *result = continue_pop_result(ctx, KosOp_ARG(insn));

  if (unlikely(! result && KosOp_ARG(insn)))
    RESULT_RAISE();

  if (likely(KosDynNode_HAS_CAP(region, KOS_DYN_CAP_LOOP_REGION))) {
    kos_dyn_region_continue(ctx, region, result);
    RESULT_NEXT_POLL(ctx);
  }

  {
    /* the walk consumes result on every answer */
    KosOpResult wr = kos_dyn_unwind_to_loop(
        ctx, KOS_XFER_EVENT_CONTINUE,
        result ? result : Py_NewRef(Py_None));

    if (unlikely(wr.kind != KOS_RES_NORMAL))
      TAILCALL(kos_eval_relay, ctx, (void *) (uintptr_t) wr.kind, wr.val);
    RESULT_NEXT_POLL(ctx);
  }
}


// The end.
