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
   OBJECT_THROW: stack [iter, exc] -> [element]. exc, an exception
   instance or class, raised inside iter
   (KosContext_ThrowResumeRequest), for any iterator: a provider takes
   it through its suite, a python iterator through throw or athrow,
   and one with neither gets it raised here. What iter yields in
   answer is pushed by the next kind's resume; its end raises
   StopIteration. A provider already finished took nothing, and exc is
   raised in place of its end. The iterator comes off the stack and is
   the resume's owned state. Auto-await.
*/
KOS_OP_HANDLER(OBJECT_THROW) {
  KOS_SYNC_PC(ctx, insn);
  KosCacheSlot *slot = KosOp_SLOT(insn);
  KosSegment **bl = KosContext_BLOCK(ctx);
  PyObject *const *pair = kos_stack_tail_ptr_fast(*bl, 2);
  KosIterRequest req;
  PyObject *raised;
  PyObject *iter;
  PyObject *typ = NULL;
  PyObject *exc = NULL;
  KosOpResult r;

  /* a python sync iterator of the type the site cached, with no
     instance throw of its own, thrown an instance: its throw answers
     in hand, so the pair is replaced by what it yields with no request
     made; its end stays the StopIteration it raised */
  if (likely(pair) && PyExceptionInstance_Check(pair[1])) {
    PyObject *meth;
    int hit = kos_iter_cached_sync_method(slot, pair[0], str_throw, &meth);

    if (unlikely(hit < 0))
      RESULT_RAISE();
    if (hit) {
      PyObject *argv[2] = { pair[0], pair[1] };
      PyObject *res = PyObject_Vectorcall(meth, argv, 2, NULL);

      Py_DECREF(meth);
      if (unlikely(! res))
        RESULT_RAISE();
      kos_stack_replace2_fast(bl, res);
      RESULT_NEXT(ctx);
    }
  }

  raised = KosContext_StackPopRef(ctx);
  if (unlikely(! raised))
    RESULT_RAISE();
  iter = KosContext_StackPopRef(ctx);
  if (unlikely(! iter)) {
    Py_DECREF(raised);
    RESULT_RAISE();
  }

  if (unlikely(KosExc_NormalizeThrow(raised, NULL, NULL, &typ, &exc) < 0)) {
    Py_DECREF(raised);
    Py_DECREF(iter);
    RESULT_RAISE();
  }
  Py_DECREF(raised);

  kos_iter_request_set_next(&req, iter);
  r = KosContext_ThrowResumeCached(ctx, &req, slot, typ, exc,
                                   &kos_next_resume_kind,
                                   &kos_next_async_resume_kind, iter);
  if (req.kind == KOS_IREQ_KIND_PROVIDER
      && r.kind == KOS_RES_RESUME && ! r.val
      && PyErr_ExceptionMatches(PyExc_StopIteration)) {
    PyErr_Clear();
    PyErr_SetObject(typ, exc);
  }
  Py_DECREF(typ);
  Py_DECREF(exc);
  if (unlikely(r.kind == KOS_RES_RAISE))
    Py_DECREF(iter);
  RESULT_ENTRY(ctx, r, &kos_next_resume_kind, iter);
}


// The end.
