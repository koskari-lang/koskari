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
  VAR_ITER: fused VAR + OBJECT_ITER. Arg = constant index of a name.
  Resolve the name in the current frame's namespace and push its
  iterator, acquired uniformly over both protocols (KosContext_IterResume).
*/
KOS_OP_HANDLER(VAR_ITER) {
  KOS_SYNC_PC(ctx, insn);
  PyObject *name = KosOp_OBJ(insn);

  PyObject *val = frame_ns_deref(ctx, name);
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
