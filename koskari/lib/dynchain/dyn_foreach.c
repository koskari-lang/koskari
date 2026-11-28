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
  Included by dynchain.c. The KOS_DYN_FOREACH region node.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynForeach === */


/**
   FOREACH region: break and continue PCs, the loop result, the
   iteration request (iterator, its slots, its kind), and the extent
   of the iterator's close, idle and not entered: a loop that holds
   its iterator alone is given the close by kos_dyn_push_foreach.
*/
KosDynForeach *kos_dynforeach_new(
    KosDynNode *parent,
    KosOp *break_pc,
    KosOp *continue_pc) {

  KosDynForeach *node = kos_dynnode_alloc(KOS_DYN_FOREACH);

  if (! node)
    return NULL;

  kos_dynnode_init(node, KOS_DYN_FOREACH, parent, KOS_DYN_CAP_LOOP_REGION);
  KosDynForeach_BREAK_PC(node) = break_pc;
  KosDynForeach_CONTINUE_PC(node) = continue_pc;
  KosDynForeach_RESULT(node) = NULL;
  KosDynForeach_REQ(node)->iter = NULL;
  KosDynForeach_REQ(node)->islots = NULL;
  KosDynForeach_REQ(node)->send = NULL;
  KosDynForeach_REQ(node)->kind = KOS_IREQ_KIND_NONE;
  KosDynForeach_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynForeach_ENTERED(node) = 0;
  KosDynForeach_OB(node)->kind = KOS_OB_NONE;
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  return node;
}


/**
   Whether a for-each can be part of a continuation's template. A node
   whose close is in flight cannot, nor can what was stored for its
   completion. Returns 0, or -1 with the refusal set.
*/
static int kos_dynforeach_capturable(KosDynForeach *node) {

  if (KosDynForeach_PHASE(node) == KOS_EXTENT_LEAVING
      || KosDynForeach_OB(node)->kind != KOS_OB_NONE) {
    kos_raise_prompt_unreachable(
        NULL, "close",
        "cannot capture a continuation from inside a for-each whose"
        " iterator's %s is in flight");
    return -1;
  }
  return 0;
}


/**
   Clone iterator and result refs for continuation capture. The copy
   is the loop its body already entered: one that owns its iterator
   closes it when that copy exits locally, and a second close of a
   closed iterator does nothing. An exhausted loop's copy stays left.
*/
KosDynForeach *kos_dynforeach_clone(KosDynForeach *node) {
  KosDynForeach *clone;

  if (kos_dynforeach_capturable(node) < 0)
    return NULL;

  clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynForeach_PHASE(clone) =
      (KosDynForeach_PHASE(node) == KOS_EXTENT_LEFT)
          ? KOS_EXTENT_LEFT : KOS_EXTENT_IDLE;
  KosDynForeach_ENTERED(clone) = KosDynForeach_ENTERED(node);
  KosDynForeach_OB(clone)->kind = KOS_OB_NONE;
  KosDynForeach_BREAK_PC(clone) = KosDynForeach_BREAK_PC(node);
  KosDynForeach_CONTINUE_PC(clone) = KosDynForeach_CONTINUE_PC(node);
  KosDynForeach_RESULT(clone) = KosDynForeach_RESULT(node);
  Py_XINCREF(KosDynForeach_RESULT(clone));
  *KosDynForeach_REQ(clone) = *KosDynForeach_REQ(node);
  Py_XINCREF(KosDynForeach_REQ(clone)->iter);
  return clone;
}


/**
   DECREF result, iterator and what the close was holding; return node
   to freelist.
*/
void kos_dynforeach_free(KosDynForeach *node) {
  Py_CLEAR(KosDynForeach_RESULT(node));
  Py_CLEAR(KosDynForeach_REQ(node)->iter);
  kos_dyn_ob_clear(KosDynForeach_OB(node));
  kos_dynnode_return_to_freelist((KosDynNode *) node);
}


static int dynnode_to_dict_foreach(KosDynNode *node, PyObject *data) {

  if (snapshot_set_uint(data, "break_pc",
                        kos_insn_pc(KosDynForeach_BREAK_PC(
                            (KosDynForeach *) node))) < 0)
    return -1;
  if (snapshot_set_uint(data, "continue_pc",
                        kos_insn_pc(KosDynForeach_CONTINUE_PC(
                            (KosDynForeach *) node))) < 0)
    return -1;
  if (snapshot_set_int(data, "enabled",
                       KosDynForeach_ENABLED((KosDynForeach *) node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "result",
      KosDynForeach_RESULT((KosDynForeach *) node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "iter",
      KosDynForeach_ITER((KosDynForeach *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "owns",
      KosDynNode_HAS_CAP(node, KOS_DYN_CAP_LEAVES) != 0) < 0)
    return -1;
  if (snapshot_set_int(data, "phase",
      (int) KosDynForeach_PHASE((KosDynForeach *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "obligation",
      (int) KosDynForeach_OB((KosDynForeach *) node)->kind) < 0)
    return -1;
  return 0;
}


/**
   Push FOREACH as DYN_TOP. owns gives the loop the close of its
   iterator: KOS_DYN_CAP_LEAVES and an entered extent, set before the
   push so every node pushed above finds the skip bit. Callers: opcode
   PUSH_FOREACH.
*/
KosDynForeach *kos_dyn_push_foreach(
    KosContext *ctx,
    KosOp *break_pc,
    KosOp *continue_pc,
    int owns) {

  KosDynForeach *node = kos_dynforeach_new(KosContext_DYN_TOP(ctx), break_pc,
                                           continue_pc);
  if (! node)
    return NULL;
  if (owns) {
    KosDynNode_CAPS(node) |= KOS_DYN_CAP_LEAVES;
    KosDynForeach_ENTERED(node) = 1;
  }
  if (kos_dyn_push(ctx, (KosDynNode *) node) < 0) {
    kos_dynforeach_free(node);
    return NULL;
  }
  return node;
}


/**
   Pop FOREACH when top. Callers: opcode POP_FOREACH, kos_dyn_unwind_to_loop.
*/
int kos_dyn_pop_foreach(KosContext *ctx, KosDynForeach *node) {
  if (! KosContext_DYN_TOP(ctx) || KosContext_DYN_TOP(ctx) != (KosDynNode *) node) {
    PyErr_SetString(PyExc_RuntimeError, "FOREACH node is not at top of chain");
    return -1;
  }
  {
    KosDynNode *parent = KosDynNode_PARENT((KosDynNode *) node);

    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT((KosDynNode *) node) = NULL;
    kos_dynforeach_free(node);
  }
  return 0;
}


/**
   The region leaves the chain by an unlink (a transfer, or the raise
   walk once the step resume has declined). A step still in flight is
   recorded on the loop's frame, the live frame at this point, as its
   resume: the frame halted inside this region deferring the step, and
   anything else that halts the frame sits in a frame or region above.
   The region owns the iterator, so it finishes the request and clears
   the frame's resume; a transfer that follows then finds a frame with
   no halt to serve.
*/
void kos_dyn_foreach_unwind(KosContext *ctx, KosDynForeach *node) {
  KosDynFrame *frame = KosContext_FRAME(ctx);

  if (frame && KosDynFrame_RESUME_KIND(frame)) {
    kos_dyn_iter_request_finish_req(KosDynForeach_REQ(node), 0);
    kos_dynframe_clear_resume(frame);
  }
}


/**
   The region leaves the chain kept for a continuation. A step still
   in flight has its request finished, as kos_dyn_foreach_unwind does,
   since the iterator is told the step is over either way. The resume
   it left on the loop's frame stays: that frame is kept next, and the
   step in flight is what its copies resume.
*/
static void kos_dyn_foreach_keep(KosContext *ctx, KosDynForeach *node) {
  KosDynFrame *frame = KosContext_FRAME(ctx);

  if (frame && KosDynFrame_RESUME_KIND(frame))
    kos_dyn_iter_request_finish_req(KosDynForeach_REQ(node), 0);
}


/**
   The leave call of a loop that owns its iterator: the iterator's
   close. See the extent machine in dynchain.c. A step still in flight
   is finished first and the loop frame's resume cleared, as
   kos_dyn_foreach_unwind does for a loop that owns nothing. An
   exception in flight is stored on the node as the obligation the
   close runs under, and the unlink re-raises it, or chains it under
   what the close raised. The break value and a return are not
   delivered here; the unlink does that after the node is gone.
*/
static KosOpResult kos_dyn_foreach_call_leave(
    KosContext *ctx,
    KosDynForeach *node) {

  KosOpResult r;

  kos_dyn_foreach_unwind(ctx, node);

  if (PyErr_Occurred()) {
    PyObject *typ = NULL, *val = NULL, *tb = NULL;

    PyErr_Fetch(&typ, &val, &tb);
    if (kos_dyn_ob_store_exception((KosDynNode *) node, typ, val, tb) < 0)
      return EVAL_RAISE();
  }

  KosDynForeach_PHASE(node) = KOS_EXTENT_LEAVING;
  r = KosContext_CloseInto(
      ctx, KosDynForeach_REQ(node),
      (KosDynForeach_OB(node)->kind == KOS_OB_EXCEPTION)
          ? KosDynForeach_OB(node)->u.exc.value : NULL);

  /* closed in hand: the extent is left. A close that raised leaves
     the pending phase for the raise walk to abort, and one in flight
     keeps the node on the chain for the settle */
  if (r.kind == KOS_RES_NORMAL)
    KosDynForeach_PHASE(node) = KOS_EXTENT_LEFT;
  return r;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_FOREACH: visit result and iterator refs, and
   what the close is holding.
*/
static int dynnode_traverse_foreach(KosDynNode *node, visitproc visit, void *arg) {
  Py_VISIT(KosDynForeach_RESULT((KosDynForeach *) node));
  Py_VISIT(KosDynForeach_REQ(node)->iter);
  return kos_dyn_ob_traverse(KosDynForeach_OB(node), visit, arg);
}


// The end.
