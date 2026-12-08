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
   OBJECT_CLOSE: stack [iter] -> [None]. iter closed
   (KosContext_CloseResumeRequest), for any iterator: a provider takes a
   GeneratorExit through its suite and None is pushed when it ends,
   and a python iterator is closed through close or aclose. A provider
   that yields under the GeneratorExit raises RuntimeError. The
   iterator comes off the stack and is the resume's owned state.
   Auto-await.
*/
KOS_OP_HANDLER(OBJECT_CLOSE) {
  KOS_SYNC_PC(ctx, insn);
  KosCacheSlot *slot = KosOp_SLOT(insn);
  KosSegment **bl = KosContext_BLOCK(ctx);
  PyObject *const *top = kos_stack_tail_ptr_fast(*bl, 1);
  const KosResumeKind *used = &kos_closed_resume_kind;
  KosIterRequest req;
  PyObject *iter;
  KosOpResult r;

  /* a python sync iterator of the type the site cached, with no
     instance close of its own: its close answers in hand, so None
     replaces it with no request made */
  if (likely(top)) {
    PyObject *meth;
    int hit = kos_iter_cached_sync_method(slot, top[0], str_close, &meth);

    if (unlikely(hit < 0))
      RESULT_RAISE();
    if (hit) {
      PyObject *res = PyObject_Vectorcall(meth, top, 1, NULL);

      Py_DECREF(meth);
      if (unlikely(! res))
        RESULT_RAISE();
      Py_DECREF(res);
      kos_stack_drop1_fast(bl);
      RESULT_STEAL(ctx, Py_NewRef(Py_None));
    }
  }

  iter = KosContext_StackPopRef(ctx);
  if (unlikely(! iter))
    RESULT_RAISE();

  kos_iter_request_set_next(&req, iter);
  r = KosContext_CloseResumeRequest(ctx, &req, slot,
                                  &kos_close_resume_kind,
                                  &kos_closed_resume_kind, iter, &used);
  if (unlikely(r.kind == KOS_RES_RAISE))
    Py_DECREF(iter);
  RESULT_ENTRY(ctx, r, used, iter);
}


// The end.
