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
  KosIterRequest req;
  PyObject *raised;
  PyObject *iter;
  PyObject *typ = NULL;
  PyObject *exc = NULL;
  KosOpResult r;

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
