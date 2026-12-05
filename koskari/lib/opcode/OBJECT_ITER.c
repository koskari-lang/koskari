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
  OBJECT_ITER: pop TOS, acquire an iterator uniformly over both
  protocols (KosContext_IterResume, PUSH_FOREACH's preference order:
  Koskari AsyncGenerator passes through, am_aiter, then the sync
  protocol), push result.
*/
KOS_OP_HANDLER(OBJECT_ITER) {
  KOS_SYNC_PC(ctx, insn);
  (void) insn;

  PyObject *val = KosContext_StackPopRef(ctx);
  if (unlikely(! val))
    RESULT_RAISE();

  KosOpResult r = KosContext_IterResume(
      ctx, val, &kos_iter_acquire_resume_kind, NULL);
  Py_DECREF(val);

  if (likely(r.kind == KOS_RES_RETURN))
    RESULT_STEAL(ctx, r.val);
  RESULT_ENTRY(ctx, r, &kos_iter_acquire_resume_kind, NULL);
}


// The end.
