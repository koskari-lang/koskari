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
  BUILD_VALUES: arg = extra index. Schema COUNT (npos), CONST (kw names).
  Stack: [..., pos_0, ..., pos_{N-1}, kwd_val_0, ..., kwd_val_{M-1}] ->
  [..., values]. Pop the M keyword values into a dict under the names,
  pop the N positionals into a tuple, and push the values object that
  takes both. The class refuses a name that is no str.
*/
KOS_OP_HANDLER(BUILD_VALUES) {
  KOS_SYNC_PC(ctx, insn);
  const KosExtra *row = KosOp_ROW(insn);
  PyObject *names = KosExtra_OBJ(row, 1);
  PyObject *kwds = NULL;

  if (unlikely(! PyTuple_CheckExact(names))) {
    PyErr_Format(PyExc_RuntimeError,
                 "BUILD_VALUES names must be tuple, not %R", names);
    RESULT_RAISE();
  }

  if (PyTuple_GET_SIZE(names)) {
    kwds = KosContext_StackPopTailDictFromNames(ctx, names);
    if (unlikely(! kwds))
      RESULT_RAISE();
  }

  PyObject *args = KosContext_StackPopTail(
      ctx, (size_t) KosExtra_IMM(row, 0));
  if (unlikely(! args)) {
    Py_XDECREF(kwds);
    RESULT_RAISE();
  }

  RESULT_STEAL(ctx, KosValues_FromParts(args, kwds));
}


// The end.
