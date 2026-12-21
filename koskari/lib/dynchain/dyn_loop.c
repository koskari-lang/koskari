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
  Included by dynchain.c. The KOS_DYN_LOOP region node.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynLoop === */


/**
   LOOP region: break/continue PCs and optional continue result.
*/
KosDynLoop *kos_dynloop_new(
    KosDynNode *parent,
    KosOp *break_pc,
    KosOp *continue_pc) {

  KosDynLoop *node = kos_dynnode_alloc(KOS_DYN_LOOP);

  if (! node)
    return NULL;

  kos_dynnode_init(node, KOS_DYN_LOOP, parent, KOS_DYN_CAP_LOOP_REGION);
  KosDynLoop_BREAK_PC(node) = break_pc;
  KosDynLoop_CONTINUE_PC(node) = continue_pc;
  KosDynLoop_RESULT(node) = NULL;
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  return node;
}


/**
   The copy of a live LOOP that a continuation's template holds: the
   PCs and a reference to the result. The enabled state travels with
   the capabilities the base copy takes. Callers: kos_dyn_capture.
*/
static KosDynLoop *kos_dynloop_capture(KosDynLoop *node) {
  KosDynLoop *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynLoop_BREAK_PC(clone) = KosDynLoop_BREAK_PC(node);
  KosDynLoop_CONTINUE_PC(clone) = KosDynLoop_CONTINUE_PC(node);
  KosDynLoop_RESULT(clone) = KosDynLoop_RESULT(node);
  Py_XINCREF(KosDynLoop_RESULT(clone));
  return clone;
}


/**
   The copy of a template's LOOP that an application attaches: the PCs
   and a reference to the result. The enabled state travels with the
   capabilities the base copy takes. Callers: kos_dyn_apply.
*/
static KosDynLoop *kos_dynloop_apply(KosDynLoop *node) {
  KosDynLoop *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynLoop_BREAK_PC(clone) = KosDynLoop_BREAK_PC(node);
  KosDynLoop_CONTINUE_PC(clone) = KosDynLoop_CONTINUE_PC(node);
  KosDynLoop_RESULT(clone) = KosDynLoop_RESULT(node);
  Py_XINCREF(KosDynLoop_RESULT(clone));
  return clone;
}


/**
   DECREF RESULT; return node to freelist.
*/
void kos_dynloop_free(KosDynLoop *node) {
  Py_CLEAR(KosDynLoop_RESULT(node));
  kos_dynnode_return_to_freelist(node);
}


static int dynnode_to_dict_loop(KosDynNode *node, PyObject *data) {

  if (snapshot_set_uint(data, "break_pc",
                        kos_insn_pc(KosDynLoop_BREAK_PC(
                            (KosDynLoop *) node))) < 0)
    return -1;
  if (snapshot_set_uint(data, "continue_pc",
                        kos_insn_pc(KosDynLoop_CONTINUE_PC(
                            (KosDynLoop *) node))) < 0)
    return -1;
  if (snapshot_set_int(data, "enabled",
                       KosDynLoop_ENABLED((KosDynLoop *) node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "result",
      KosDynLoop_RESULT((KosDynLoop *) node)) < 0)
    return -1;
  return 0;
}


/**
   Push LOOP as DYN_TOP. Callers: opcode PUSH_LOOP.
*/
KosDynLoop *kos_dyn_push_loop(
    KosContext *ctx,
    KosOp *break_pc,
    KosOp *continue_pc) {

  KosDynLoop *node = kos_dynloop_new(KosContext_DYN_TOP(ctx), break_pc,
                                     continue_pc);
  if (! node)
    return NULL;
  if (kos_dyn_push(ctx, (KosDynNode *) node) < 0) {
    kos_dynloop_free(node);
    return NULL;
  }
  return node;
}


/**
   Pop LOOP when top. Callers: opcode POP_LOOP, kos_dynloop_handle.
*/
int kos_dyn_pop_loop(KosContext *ctx, KosDynLoop *node) {
  if (! KosContext_DYN_TOP(ctx) || KosContext_DYN_TOP(ctx) != (KosDynNode *) node) {
    PyErr_SetString(PyExc_RuntimeError, "LOOP node is not at top of chain");
    return -1;
  }
  {
    KosDynNode *parent = KosDynNode_PARENT(node);

    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT(node) = NULL;
    kos_dynloop_free(node);
  }
  return 0;
}


/**
   A break or a continue reaches the LOOP it is for, which is
   dyn_top: every node above it has left. A continue keeps val as the
   region's result, clears the frame's operands and sends the frame to
   the continue pc; the node stays. A break ends the region: the node
   is popped, val is pushed as the value of the loop, and the frame goes
   on at the break pc. Any other signal passes. val is consumed.
   Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dynloop_handle(
    KosContext *ctx,
    KosDynLoop *node,
    KosXferEvent event,
    PyObject *val,
    KosOpResult *out) {

  KosOp *break_pc;

  switch (event) {
    case KOS_XFER_EVENT_CONTINUE:
      Py_XSETREF(KosDynLoop_RESULT(node), val);
      if (KosContext_StackClear(ctx) < 0) {
        *out = EVAL_RAISE();
        return KOS_HANDLE_ERROR;
      }
      KosContext_SET_PC(ctx, KosDynLoop_CONTINUE_PC(node));
      *out = EVAL_NORMAL();
      return KOS_HANDLE_CONSUMED;

    case KOS_XFER_EVENT_BREAK:
      /* read before the pop, which frees the node */
      break_pc = KosDynLoop_BREAK_PC(node);
      if (kos_dyn_pop_loop(ctx, node) < 0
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
   GC traverse a KOS_DYN_LOOP: visit optional continue result.
*/
static int dynnode_traverse_loop(KosDynNode *node, visitproc visit, void *arg) {
  Py_VISIT(KosDynLoop_RESULT((KosDynLoop *) node));
  return 0;
}


// The end.
