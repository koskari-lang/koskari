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
   OBJECT_SEND: stack [iter, value] -> [element]. One step of iter
   with value sent in (KosContext_SendResumeBound), for any iterator:
   a provider takes it through its suite, a python iterator through
   send or asend, and a send of None is a next. The element is pushed
   by the next kind's resume, which runs at once when the element is
   in hand and when it arrives otherwise; the end raises StopIteration
   as it arrived, carrying a return value when the iterator gave one.
   The iterator comes off the stack and is the resume's owned state. A
   request that fails before it defers sets no resume, so the iterator
   is released here. Auto-await.
*/
KOS_OP_HANDLER(OBJECT_SEND) {
  KOS_SYNC_PC(ctx, insn);
  KosIterRequest req;
  PyObject *value;
  PyObject *iter;
  KosOpResult r;

  value = KosContext_StackPopRef(ctx);
  if (unlikely(! value))
    RESULT_RAISE();
  iter = KosContext_StackPopRef(ctx);
  if (unlikely(! iter)) {
    Py_DECREF(value);
    RESULT_RAISE();
  }

  kos_iter_request_bind_next(&req, iter);
  req.send = value;
  r = KosContext_SendResumeBound(ctx, &req, KosOp_SLOT(insn),
                                 &kos_next_resume_kind, iter);
  Py_DECREF(value);
  if (unlikely(r.kind == KOS_RES_RAISE))
    Py_DECREF(iter);
  RESULT_ENTRY(ctx, r, &kos_next_resume_kind, iter);
}


// The end.
