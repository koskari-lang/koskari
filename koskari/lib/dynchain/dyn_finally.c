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
  Included by dynchain.c. The KOS_DYN_FINALLY region node.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynFinally (finally region) === */


/**
   Allocate FINALLY with handler_pc; handles RAISE and RETURN when enabled.
*/
KosDynFinally *kos_dynfinally_new(KosDynNode *parent, KosOp *handler_pc) {
  KosDynFinally *node = kos_dynnode_alloc(KOS_DYN_FINALLY);

  if (! node)
    return NULL;

  kos_dynnode_init(node, KOS_DYN_FINALLY, parent,
                   0);
  KosDynFinally_HANDLER_PC(node) = handler_pc;
  KosDynFinally_ENABLED(node) = 1;
  KosDynFinally_HANDLING_RAISE(node) = 0;
  KosDynFinally_HANDLING_CONTROL(node) = 0;
  kos_exc_slot_init(KosDynFinally_EXC(node));
  KosExc_Init(KosDynFinally_HANDLING(node));
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  return node;
}


/**
   The copy of a live FINALLY that a continuation's template holds:
   the finally state and the exception slot, and a region handling an
   exception holds it at rest in the copy (kos_exc_slot_capture),
   handled giving the exception and taking what the region displaced.
   Callers: kos_dyn_capture.
*/
static KosDynFinally *kos_dynfinally_capture(
    KosDynFinally *node,
    KosExcState *handled) {

  KosDynFinally *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynFinally_HANDLER_PC(clone) = KosDynFinally_HANDLER_PC(node);
  KosDynFinally_ENABLED(clone) = KosDynFinally_ENABLED(node);
  KosDynFinally_HANDLING_RAISE(clone) = KosDynFinally_HANDLING_RAISE(node);
  KosDynFinally_HANDLING_CONTROL(clone) = KosDynFinally_HANDLING_CONTROL(node);
  kos_exc_slot_copy(KosDynFinally_EXC(clone), KosDynFinally_EXC(node));
  KosExc_Init(KosDynFinally_HANDLING(clone));
  KosExc_Copy(KosDynFinally_HANDLING(clone), KosDynFinally_HANDLING(node));
  kos_exc_slot_capture(KosDynFinally_EXC(clone), handled);
  return clone;
}


/**
   The copy of a template's FINALLY that an application attaches: the
   finally state and the exception slot as they stand. A slot at rest
   goes back on the thread as the copy is entered
   (kos_dynfinally_enter). Callers: kos_dyn_apply.
*/
static KosDynFinally *kos_dynfinally_apply(KosDynFinally *node) {
  KosDynFinally *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynFinally_HANDLER_PC(clone) = KosDynFinally_HANDLER_PC(node);
  KosDynFinally_ENABLED(clone) = KosDynFinally_ENABLED(node);
  KosDynFinally_HANDLING_RAISE(clone) = KosDynFinally_HANDLING_RAISE(node);
  KosDynFinally_HANDLING_CONTROL(clone) = KosDynFinally_HANDLING_CONTROL(node);
  kos_exc_slot_copy(KosDynFinally_EXC(clone), KosDynFinally_EXC(node));
  KosExc_Init(KosDynFinally_HANDLING(clone));
  KosExc_Copy(KosDynFinally_HANDLING(clone), KosDynFinally_HANDLING(node));
  return clone;
}


/**
   Whether a live FINALLY is in the phase its template copy recorded:
   its handler enabled or not, and handling a raise or a control
   transfer or neither, as the copy is. Whether each is handling an
   exception is in the caps the caller compared (KOS_DYN_CAP_EFFECT).
   Callers: kos_dyn_node_same_phase.
*/
static KosSamePhase kos_dynfinally_same_phase(
    KosDynFinally *live,
    KosDynFinally *tmpl) {

  return KosDynFinally_ENABLED(live) == KosDynFinally_ENABLED(tmpl)
      && KosDynFinally_HANDLING_RAISE(live)
         == KosDynFinally_HANDLING_RAISE(tmpl)
      && KosDynFinally_HANDLING_CONTROL(live)
         == KosDynFinally_HANDLING_CONTROL(tmpl)
      ? KOS_SAME_PHASE_YES : KOS_SAME_PHASE_NO;
}


/**
   Whether a FINALLY's enter has anything to do: it holds a handled
   exception to put back (KOS_DYN_CAP_EFFECT). Callers:
   kos_dyn_node_has_enter.
*/
static int kos_dynfinally_has_enter(KosDynFinally *node) {
  return KosDynNode_HAS_CAP(node, KOS_DYN_CAP_EFFECT);
}


/**
   A FINALLY goes back onto a chain: one that left while handling an
   exception, its slot FROZEN, puts it back on the thread and records
   what was handler-visible before it (kos_exc_slot_in, which leaves
   any other slot as it is). Callers: kos_dyn_enter.
*/
static void kos_dynfinally_enter(KosContext *ctx, KosDynFinally *node) {
  kos_exc_slot_in(ctx, KosDynFinally_EXC(node));
}


/**
   A FINALLY leaves a chain, as a TRY does (kos_dyntry_leave): one
   that is handling an exception takes it into its slot and gives back
   the state it displaced. Callers: kos_dyn_leave,
   kos_dyn_pop_finally.
*/
static void kos_dynfinally_leave(KosContext *ctx, KosDynFinally *node) {
  kos_exc_slot_out(ctx, KosDynFinally_EXC(node));
}


/**
   A local signal is offered to a FINALLY at dyn_top. An enabled
   FINALLY takes every one, to run its body: a raise, a return, and a
   loop's break or continue. It is disabled, the frame's operands are
   cleared and the pc moves to the handler.

   A raise is taken as a TRY takes one (kos_dyntry_handle), and the
   FINALLY also keeps a reference of its own for the re-raise at
   POP_FINALLY, which a region nested in the body must not disturb.

   A return, break or continue leaves val on the stack for the body
   and records path, so POP_FINALLY re-issues the signal once the body
   is done. val is consumed.

   A transfer never comes here and never runs a finally body: its
   LEAVING unlinks the region. Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dynfinally_handle(
    KosContext *ctx,
    KosDynFinally *node,
    KosXferEvent event,
    PyObject *val,
    KosPendingReturnKind path,
    KosOpResult *out) {

  if (! KosDynFinally_ENABLED(node))
    return KOS_HANDLE_PASS;

  switch (event) {
    case KOS_XFER_EVENT_RAISE: {
      KosExcState raised;

      if (KosContext_StackClear(ctx) < 0) {
        *out = EVAL_FATAL();
        return KOS_HANDLE_ERROR;
      }
      SAYF("[try_local] CONSUMED region=FINALLY handler_pc=%u\n",
           (unsigned) kos_insn_pc(KosDynFinally_HANDLER_PC(node)));
      KosContext_SET_PC(ctx, KosDynFinally_HANDLER_PC(node));
      KosDynFinally_ENABLED(node) = 0;

      KosExc_Init(&raised);
      kos_eval_note_crossed_frame(ctx);
      KosExc_TakeRaised(&raised);
      kos_exc_slot_displace(KosDynFinally_EXC(node));
      KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
      KosExc_Clear(KosDynFinally_HANDLING(node));
      KosExc_Copy(KosDynFinally_HANDLING(node), &raised);
      KosExc_Install(&raised);
      KosDynFinally_HANDLING_RAISE(node) = 1;

      *out = EVAL_REPROLOGUE();
      return KOS_HANDLE_CONSUMED;
    }
    case KOS_XFER_EVENT_RETURN:
    case KOS_XFER_EVENT_BREAK:
    case KOS_XFER_EVENT_CONTINUE:
      if (KosContext_StackClear(ctx) < 0
          || KosContext_StackPushRef(ctx, val) < 0) {
        Py_DECREF(val);
        *out = EVAL_RAISE();
        return KOS_HANDLE_ERROR;
      }
      Py_DECREF(val);
      if (KosContext_FRAME(ctx))
        KosContext_SET_PC(ctx, KosDynFinally_HANDLER_PC(node));
      KosDynFinally_ENABLED(node) = 0;
      KosDynFinally_HANDLING_CONTROL(node) = path;
      if (KOS_XFER_TRACE)
        SAYF("[xfer] handle: delivered to FINALLY, pc=%u",
             (unsigned) kos_insn_pc(KosDynFinally_HANDLER_PC(node)));

      *out = EVAL_REPROLOGUE();
      return KOS_HANDLE_CONSUMED;
    default:
      return KOS_HANDLE_PASS;
  }
}


/**
   Release both exception states; return node to freelist.
*/
void kos_dynfinally_free(KosDynFinally *node) {
  KosExc_Clear(&KosDynFinally_EXC(node)->saved);
  KosExc_Clear(KosDynFinally_HANDLING(node));
  kos_dynnode_return_to_freelist((KosDynNode *) node);
}


static int dynnode_to_dict_finally(KosDynNode *node, PyObject *data) {

  if (snapshot_set_uint(data, "handler_pc",
                        kos_insn_pc(KosDynFinally_HANDLER_PC(
                            (KosDynFinally *) node))) < 0)
    return -1;
  if (snapshot_set_int(data, "enabled",
                       KosDynFinally_ENABLED((KosDynFinally *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "handling_raise",
      KosDynFinally_HANDLING_RAISE((KosDynFinally *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "handling_control",
      KosDynFinally_HANDLING_CONTROL((KosDynFinally *) node)) < 0)
    return -1;
  return 0;
}


/**
   Push FINALLY as DYN_TOP. Callers: opcode PUSH_FINALLY.
*/
KosDynFinally *kos_dyn_push_finally(KosContext *ctx, KosOp *handler_pc) {
  KosDynFinally *node = kos_dynfinally_new(KosContext_DYN_TOP(ctx), handler_pc);
  if (! node)
    return NULL;
  if (kos_dyn_push(ctx, (KosDynNode *) node) < 0) {
    kos_dynfinally_free(node);
    return NULL;
  }
  return node;
}


/**
   Pop the FINALLY that is the top of the chain; the caller has read it
   from there and tested its kind. Callers: opcode POP_FINALLY.
*/
int kos_dyn_pop_finally(KosContext *ctx, KosDynFinally *node) {

  KosDynNode *parent = KosDynNode_PARENT((KosDynNode *) node);

  kos_dynfinally_leave(ctx, node);
  kos_dyn_commit_dyn_top(ctx, parent);
  KosDynNode_PARENT((KosDynNode *) node) = NULL;
  kos_dynfinally_free(node);
  return 0;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_FINALLY: both exception states.
*/
static int dynnode_traverse_finally(KosDynNode *node, visitproc visit, void *arg) {
  int res = KosExc_Traverse(&KosDynFinally_EXC(node)->saved, visit, arg);

  if (res)
    return res;
  return KosExc_Traverse(KosDynFinally_HANDLING((KosDynFinally *) node),
                         visit, arg);
}


// The end.
