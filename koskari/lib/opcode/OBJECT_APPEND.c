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
  OBJECT_APPEND: stack [..., list, value] -> [...].
  Append value to list in place; pop both. Does not push. The list is
  the program's own and is never copied. For a #list-append whose list
  is an expression; one whose list is a variable is VAR_LIST_APPEND.
  TypeError when the list slot is not a list.
*/
KOS_OP_HANDLER(OBJECT_APPEND) {
  KOS_SYNC_PC(ctx, insn);

  PyObject *const *ptr = KosContext_StackTailPtr(ctx, 2);
  if (unlikely(! ptr))
    RESULT_RAISE();

  PyObject *list = ptr[0];
  /* the type error names the type, as the VAR and FAST forms do */
  if (unlikely(! PyList_Check(list))) {
    PyErr_Format(PyExc_TypeError,
                 "#list-append requires a list, not %.200s",
                 Py_TYPE(list)->tp_name);
    RESULT_RAISE();
  }

  if (unlikely(PyList_Append(list, ptr[1]) < 0))
    RESULT_RAISE();

  KosContext_StackDropNoErr(ctx, 2);
  RESULT_NEXT(ctx);
}


// The end.
