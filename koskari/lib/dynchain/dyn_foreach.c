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
   FOREACH region: break and continue PCs, the loop result, and the
   iteration request (iterator, its slots, its kind).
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
  KosDynForeach_REQ(node)->type_version = 0;
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  return node;
}


/**
   The copy of a live FOREACH that a continuation's template holds:
   the PCs, a reference to the result, and the request with a
   reference to its iterator. Callers: kos_dyn_capture.
*/
static KosDynForeach *kos_dynforeach_capture(KosDynForeach *node) {
  KosDynForeach *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynForeach_BREAK_PC(clone) = KosDynForeach_BREAK_PC(node);
  KosDynForeach_CONTINUE_PC(clone) = KosDynForeach_CONTINUE_PC(node);
  KosDynForeach_RESULT(clone) = KosDynForeach_RESULT(node);
  Py_XINCREF(KosDynForeach_RESULT(clone));
  *KosDynForeach_REQ(clone) = *KosDynForeach_REQ(node);
  Py_XINCREF(KosDynForeach_REQ(clone)->iter);
  return clone;
}


/**
   The copy of a template's FOREACH that an application attaches: the
   PCs, a reference to the result, and the request with a reference to
   its iterator. Callers: kos_dyn_apply.
*/
static KosDynForeach *kos_dynforeach_apply(KosDynForeach *node) {
  KosDynForeach *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynForeach_BREAK_PC(clone) = KosDynForeach_BREAK_PC(node);
  KosDynForeach_CONTINUE_PC(clone) = KosDynForeach_CONTINUE_PC(node);
  KosDynForeach_RESULT(clone) = KosDynForeach_RESULT(node);
  Py_XINCREF(KosDynForeach_RESULT(clone));
  *KosDynForeach_REQ(clone) = *KosDynForeach_REQ(node);
  Py_XINCREF(KosDynForeach_REQ(clone)->iter);
  return clone;
}


/**
   DECREF result and iterator; return node to freelist.
*/
void kos_dynforeach_free(KosDynForeach *node) {
  Py_CLEAR(KosDynForeach_RESULT(node));
  Py_CLEAR(KosDynForeach_REQ(node)->iter);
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
  return 0;
}


/**
   Push FOREACH as DYN_TOP. Callers: opcode PUSH_FOREACH.
*/
KosDynForeach *kos_dyn_push_foreach(
    KosContext *ctx,
    KosOp *break_pc,
    KosOp *continue_pc) {

  KosDynForeach *node = kos_dynforeach_new(KosContext_DYN_TOP(ctx), break_pc,
                                           continue_pc);
  if (! node)
    return NULL;
  if (kos_dyn_push(ctx, (KosDynNode *) node) < 0) {
    kos_dynforeach_free(node);
    return NULL;
  }
  return node;
}


/**
   Pop FOREACH when top. Callers: opcode POP_FOREACH,
   kos_dynforeach_handle.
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
   End the step of node's iterator that frame waits on, with no
   delivery coming. The resume stays on the frame, marked as a copied
   wait, so nothing after this tells the iterator again. A no-op when
   the frame waits on anything else. Callers: kos_dynforeach_leave,
   kos_dynforeach_restore.
*/
static void kos_dyn_foreach_end_step(
    KosDynForeach *node,
    KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);

  /* a step kind with no abandon is a step instruction's, whose
     iterator the region holds */
  if (! kind || ! kind->steps || kind->abandon)
    return;

  if (kos_dynframe_take_step(frame))
    kos_dyn_iter_request_finish_req(KosDynForeach_REQ(node), 0);
  KosDynFrame_FLAGS(frame) |= KOS_FRAME_STEP_COPIED;
}


/**
   A FOREACH leaves a chain, freed or kept. A step still in flight is
   recorded on the loop's frame, the live frame at this point, as its
   resume: the frame halted inside this region deferring the step, and
   anything else that halts the frame sits in a frame or region above.
   The region owns the iterator, so it finishes the request, the
   iterator being told the step is over either way. The resume stays
   the frame's: a frame kept next carries it into its copies, which
   resume the step, and a frame that stays on the chain has it cleared
   by whoever resumes it (the transfer's restore or its delivery). The
   raise walk offers the failure to the frame's resume before it
   reaches the region, so it finds none here. Callers: kos_dyn_leave.
*/
static void kos_dynforeach_leave(KosContext *ctx, KosDynForeach *node) {
  KosDynFrame *frame = KosContext_FRAME(ctx);

  if (frame)
    kos_dyn_foreach_end_step(node, frame);
}


/**
   A FOREACH of the seam's run stays on the chain through an
   application: a step still in flight is the one the run's frame, the
   live frame at this point, waits on, and it ends here with no
   delivery, before that frame gives its resume up for the copy's. The
   iterator is not restored: it streams on from where it is. Callers:
   kos_dyn_restore.
*/
static void kos_dynforeach_restore(KosContext *ctx, KosDynForeach *node) {

  kos_dyn_foreach_end_step(node, KosContext_FRAME(ctx));
}


/**
   A break or a continue reaches the FOREACH it is for, which is
   dyn_top: every node above it has left. A continue keeps val as the
   region's result, clears the frame's operands and sends the frame to
   the continue pc; the node stays. A break ends the region: the node
   is popped, val is pushed as the value of the for-each, and the frame goes
   on at the break pc. Any other signal passes. val is consumed.
   Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dynforeach_handle(
    KosContext *ctx,
    KosDynForeach *node,
    KosXferEvent event,
    PyObject *val,
    KosOpResult *out) {

  KosOp *break_pc;

  switch (event) {
    case KOS_XFER_EVENT_CONTINUE:
      Py_XSETREF(KosDynForeach_RESULT(node), val);
      if (KosContext_StackClear(ctx) < 0) {
        *out = EVAL_RAISE();
        return KOS_HANDLE_ERROR;
      }
      KosContext_SET_PC(ctx, KosDynForeach_CONTINUE_PC(node));
      *out = EVAL_NORMAL();
      return KOS_HANDLE_CONSUMED;

    case KOS_XFER_EVENT_BREAK:
      /* read before the pop, which frees the node */
      break_pc = KosDynForeach_BREAK_PC(node);
      if (kos_dyn_pop_foreach(ctx, node) < 0
          || KosContext_StackPushRef(ctx, val) < 0) {
        Py_DECREF(val);
        *out = EVAL_RAISE();
        return KOS_HANDLE_ERROR;
      }
      Py_DECREF(val);
      KosContext_SET_PC(ctx, break_pc);
      *out = EVAL_NORMAL();
      return KOS_HANDLE_CONSUMED;

    default:
      return KOS_HANDLE_PASS;
  }
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_FOREACH: visit result and iterator refs.
*/
static int dynnode_traverse_foreach(KosDynNode *node, visitproc visit, void *arg) {
  Py_VISIT(KosDynForeach_RESULT((KosDynForeach *) node));
  Py_VISIT(KosDynForeach_REQ(node)->iter);
  return 0;
}


// The end.
