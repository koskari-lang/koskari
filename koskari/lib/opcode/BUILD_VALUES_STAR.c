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
  BUILD_VALUES_STAR: arg = bitflags (1 = has a positionals tuple, 2 =
  has a keywords dict). Stack: [..., pos, kwd] -> [..., values], with
  kwd at TOS, pos and kwd present per flag. Both are built ahead of
  this instruction, pos by BUILD_ARGS or COMBINE_ARGS and kwd by
  BUILD_KWDS_NAMES or COMBINE_KWDS, so the stack is their only holder
  and the values object takes them as they are. The class refuses a
  key that is no str.
*/
KOS_OP_HANDLER(BUILD_VALUES_STAR) {
  KOS_SYNC_PC(ctx, insn);
  unsigned opa = KosOp_ARG(insn);
  PyObject *kwds = NULL;
  PyObject *args = NULL;

  if (opa & 2) {
    kwds = KosContext_StackPopRef(ctx);
    if (unlikely(! kwds))
      RESULT_RAISE();
  }

  if (opa & 1)
    args = KosContext_StackPopRef(ctx);
  else
    args = PyTuple_New(0);

  if (unlikely(! args)) {
    Py_XDECREF(kwds);
    RESULT_RAISE();
  }

  if (unlikely(! PyTuple_CheckExact(args)
               || (kwds && ! PyDict_CheckExact(kwds)))) {
    PyErr_SetString(PyExc_RuntimeError,
                    "BUILD_VALUES_STAR takes a tuple and a dict");
    Py_DECREF(args);
    Py_XDECREF(kwds);
    RESULT_RAISE();
  }

  RESULT_STEAL(ctx, KosValues_FromParts(args, kwds));
}


// The end.
