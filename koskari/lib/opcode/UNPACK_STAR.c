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
  UNPACK_STAR: arg = extra index. Schema COUNT left, COUNT right. Pop TOS,
  materialize as fast sequence, require len >= left + right. Push suffix
  scalars (len-1 .. len-right), then middle as a new list, every
  item when left and right are both 0, then prefix (left-1 .. 0) so
  first prefix is TOS.
*/
KOS_OP_HANDLER(UNPACK_STAR) {
  KOS_SYNC_PC(ctx, insn);
  const KosExtra *row = KosOp_ROW(insn);
  unsigned left = KosExtra_IMM(row, 0);
  unsigned right = KosExtra_IMM(row, 1);

  PyObject *seq = KosContext_PopUnpackSequence(
      ctx, (Py_ssize_t) (left + right), 0);
  if (unlikely(! seq))
    KOS_UNPACK_REFUSED(ctx, insn, -1);
  Py_ssize_t slen = PySequence_Fast_GET_SIZE(seq);

  /* The middle is allocated before any item is read. Before 3.12 the
     allocation can run a collection, and a finalizer there can resize
     a list: the list goes back on the stack and the instruction runs
     again, over the list as it now is. */
  Py_ssize_t count = slen - (Py_ssize_t) left - (Py_ssize_t) right;
  PyObject *middle = PyList_New(count);
  if (unlikely(! middle)) {
    Py_DECREF(seq);
    RESULT_RAISE();
  }
  if (unlikely(PySequence_Fast_GET_SIZE(seq) != slen)) {
    Py_DECREF(middle);
    if (unlikely(KosContext_StackPUSH(ctx, seq) < 0))
      RESULT_RAISE();
    RESULT_JUMP_AT(ctx, (KosOp *) insn);
  }

  Py_ssize_t k;
  /* suffix: deepest first (len-1 .. len-right) */
  for (k = slen - 1; k >= slen - (Py_ssize_t) right; k--) {
    PyObject *item = PySequence_Fast_GET_ITEM(seq, k);
    if (unlikely(KosContext_StackPushRef(ctx, item) < 0)) {
      Py_DECREF(middle);
      Py_DECREF(seq);
      RESULT_RAISE();
    }
  }

  for (k = 0; k < count; k++) {
    PyObject *item = PySequence_Fast_GET_ITEM(seq, (Py_ssize_t) left + k);
    PyList_SET_ITEM(middle, k, Py_NewRef(item));
  }

  if (unlikely(KosContext_StackPUSH(ctx, middle) < 0)) {
    Py_DECREF(seq);
    RESULT_RAISE();
  }

  for (k = (Py_ssize_t) left - 1; k >= 0; k--) {
    PyObject *item = PySequence_Fast_GET_ITEM(seq, k);
    if (unlikely(KosContext_StackPushRef(ctx, item) < 0)) {
      Py_DECREF(seq);
      RESULT_RAISE();
    }
  }

  Py_DECREF(seq);
  RESULT_NEXT(ctx);
}


// The end.
