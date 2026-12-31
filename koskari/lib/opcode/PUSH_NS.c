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
   PUSH_NS: insn.arg = extra row index. Schema: CONST (nspec cpool idx),
   CONST (names cpool idx or None), NOARG, NOARG. Count opa = len(names)
   if names is a tuple, else 0 if names is None.

   Stack: opa == 0: no values. opa > 0: [val0, ..., val_{opa-1}] with TOS =
   last value. NSPEC and NAMES come from the constant pool only.
*/

KOS_OP_HANDLER(PUSH_NS) {
  KOS_SYNC_PC(ctx, insn);
  const KosExtra *row = KosOp_ROW(insn);
  PyObject *nspec = NULL;
  PyObject *names = NULL;
  PyObject *const *args = NULL;
  PyObject *parent = CURRENT_NS();
  PyObject *new_ns = NULL;
  int opa = 0;

  /* The spec and the names are borrowed from the row: the pool owns
     them for the life of the code, and the frame holds the code while
     this instruction runs. */
  nspec = KosExtra_OBJ(row, 0);
  names = KosExtra_OBJ(row, 1);

  if (unlikely(! KosNamespaceSpec_CheckExact(nspec))) {
    PyErr_Format(PyExc_RuntimeError,
                 "PUSH_NS spec must be a NamespaceSpec, not %R", nspec);
    RESULT_RAISE();
  }

  if (unlikely(names == Py_None)) {
    opa = 0;
    names = NULL;

  } else {
    if (unlikely(! PyTuple_CheckExact(names))) {
      PyErr_Format(PyExc_RuntimeError,
                   "PUSH_NS names must be tuple or None, not %R", names);
      RESULT_RAISE();
    }
    opa = (int) PyTuple_GET_SIZE(names);
  }

  if (opa > 0) {
    args = KosContext_StackTailPtr(ctx, (size_t) opa);
    if (unlikely(! args)) {
      PyErr_SetString(PyExc_RuntimeError, "PUSH_NS stack underrun");
      RESULT_RAISE();
    }
  }

  /* The frame's namespace is the new scope's parent. A frame holds a
     KosNamespace and nothing else: no other mapping ever stands in for
     one, so the parent is passed as it is. */
  new_ns = KosNamespace_FromSpec(nspec, parent);
  if (unlikely(! new_ns)) {
    RESULT_RAISE();
  }

  if (opa > 0) {
    for (int i = 0; i < opa; i++) {
      PyObject *name = PyTuple_GET_ITEM(names, i);
      PyObject *val = args[i];
      if (unlikely(KosNamespace_Store(new_ns, name, val) < 0)) {
        Py_DECREF(new_ns);
        RESULT_RAISE();
      }
    }
    KosContext_StackDropNoErr(ctx, (size_t) opa);
  }

  KosDynNs *const ns_node = kos_dyn_push_ns(ctx, new_ns);
  if (unlikely(! ns_node)) {
    RESULT_RAISE();
  }

  RESULT_NEXT(ctx);
}


// The end.
