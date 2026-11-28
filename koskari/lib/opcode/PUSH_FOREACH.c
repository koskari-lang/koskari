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
   PUSH_FOREACH: no arg. Break target is the instruction after the
   POP_FOREACH closing the FOREACH extent, resolved once per site into
   the cache slot. Stack: [iterable].
   Pops iterable, creates iterator, stores it in region (result defaults
   to NULL), pushes FOREACH region (with its own segment). Continue target =
   next insn. A region whose loop holds the only reference to an
   iterator that can be closed owns it, and closes it when the loop is
   left by a break, a return or a raise.
*/

KOS_OP_HANDLER(PUSH_FOREACH) {
  KOS_SYNC_PC(ctx, insn);
  KosOp *pop;

  PyObject *iterable = KosContext_StackPopRef(ctx);
  if (! iterable) {
    PyErr_SetString(PyExc_RuntimeError, "PUSH_FOREACH: missing iterable");
    RESULT_RAISE();
  }

  /* break continues after the POP_FOREACH that closes the extent */
  if (kos_site_extent_close(ctx, insn, KOS_EXT_FOREACH, "PUSH_FOREACH",
                            &pop) < 0) {
    Py_DECREF(iterable);
    RESULT_RAISE();
  }

  /* Create iterator from iterable (sync or async) */
  PyObject *iter = kos_iter_acquire(iterable);
  Py_DECREF(iterable);
  if (! iter)
    RESULT_RAISE();

  /* The loop closes its iterator on an early exit when the reference
     in hand is the only one, and the iterator has a close to run: a
     list's iterator, held alone like any fresh one, has none, and its
     loop carries nothing for it. */
  int owns = kos_object_unique(iter) && kos_iter_closable_object(iter);

  /* Push region */
  KosDynNode *region = (KosDynNode *) kos_dyn_push_foreach(
    ctx, pop + 1, ((KosOp *) insn) + 1, owns);
  if (! region) {
    Py_DECREF(iter);
    PyErr_NoMemory();
    RESULT_RAISE();
  }

  /* Set the request record for the loop's lifetime, handing it the
     iterator reference; per-step drives only touch the mode. */
  kos_dyn_iter_request_bind_iter(KosDynForeach_REQ(region), iter);

  RESULT_NEXT(ctx);
}


// The end.
