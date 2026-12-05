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
   Pops iterable, acquires its iterator (KosContext_IterResume), and
   enters the FOREACH region over it (kos_foreach_enter): the region
   pushed with its own segment, the iterator in its request, the result
   defaulting to NULL. Continue target = next insn. An iterator the
   acquire has to call a Koskari method for reaches the region through
   the acquire's resume, whose state is this instruction.
*/

KOS_OP_HANDLER(PUSH_FOREACH) {
  KOS_SYNC_PC(ctx, insn);
  KosOpResult r;

  PyObject *iterable = KosContext_StackPopRef(ctx);
  if (! iterable) {
    PyErr_SetString(PyExc_RuntimeError, "PUSH_FOREACH: missing iterable");
    RESULT_RAISE();
  }

  r = KosContext_IterResume(
      ctx, iterable, &kos_foreach_acquire_resume_kind, (void *) insn);
  Py_DECREF(iterable);

  if (likely(r.kind == KOS_RES_RETURN)) {
    if (unlikely(kos_foreach_enter(ctx, (KosOp *) insn, r.val) < 0))
      RESULT_RAISE();
    RESULT_NEXT(ctx);
  }
  RESULT_ENTRY(ctx, r, &kos_foreach_acquire_resume_kind, (void *) insn);
}


// The end.
