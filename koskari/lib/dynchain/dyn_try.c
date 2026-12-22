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
  Included by dynchain.c. The KOS_DYN_TRY region node.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynTry (try region) === */


/**
   Allocate TRY with handler_pc. The kind's caps carry
   KOS_DYN_CAP_INTERCEPT, for kos_dyn_handle.
*/
KosDynTry *kos_dyntry_new(KosDynNode *parent, KosOp *handler_pc) {
  KosDynTry *node = kos_dynnode_alloc(KOS_DYN_TRY);

  if (! node)
    return NULL;

  kos_dynnode_init(node, KOS_DYN_TRY, parent,
                   0);
  KosDynTry_HANDLER_PC(node) = handler_pc;
  KosDynTry_ENABLED(node) = 1;
  kos_exc_slot_init(KosDynTry_EXC(node));
  kos_dynnode_use_inline_segment((KosDynNode *) node);
  return node;
}


/**
   The copy of a live TRY that a continuation's template holds: the
   enabled flag, the handler_pc and the exception slot, and a region
   handling an exception holds it at rest in the copy
   (kos_exc_slot_capture), handled giving the exception and taking
   what the region displaced. Callers: kos_dyn_capture.
*/
static KosDynTry *kos_dyntry_capture(KosDynTry *node, KosExcState *handled) {
  KosDynTry *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynTry_HANDLER_PC(clone) = KosDynTry_HANDLER_PC(node);
  KosDynTry_ENABLED(clone) = KosDynTry_ENABLED(node);
  kos_exc_slot_copy(KosDynTry_EXC(clone), KosDynTry_EXC(node));
  kos_exc_slot_capture(KosDynTry_EXC(clone), handled);
  return clone;
}


/**
   The copy of a template's TRY that an application attaches: the
   enabled flag, the handler_pc and the exception slot as they stand.
   A slot at rest goes back on the thread as the copy is entered
   (kos_dyntry_enter). Callers: kos_dyn_apply.
*/
static KosDynTry *kos_dyntry_apply(KosDynTry *node) {
  KosDynTry *clone = kos_dynnode_clone_base(node);
  if (! clone)
    return NULL;
  KosDynTry_HANDLER_PC(clone) = KosDynTry_HANDLER_PC(node);
  KosDynTry_ENABLED(clone) = KosDynTry_ENABLED(node);
  kos_exc_slot_copy(KosDynTry_EXC(clone), KosDynTry_EXC(node));
  return clone;
}


/**
   Whether a live TRY is in the phase its template copy recorded: its
   handler enabled or not, as the copy is. Whether each is handling an
   exception is in the caps the caller compared (KOS_DYN_CAP_EFFECT).
   Callers: kos_dyn_node_same_phase.
*/
static KosSamePhase kos_dyntry_same_phase(KosDynTry *live, KosDynTry *tmpl) {
  return KosDynTry_ENABLED(live) == KosDynTry_ENABLED(tmpl)
      ? KOS_SAME_PHASE_YES : KOS_SAME_PHASE_NO;
}


/**
   Whether a TRY's enter has anything to do: it holds a handled
   exception to put back (KOS_DYN_CAP_EFFECT). Callers:
   kos_dyn_node_has_enter.
*/
static int kos_dyntry_has_enter(KosDynTry *node) {
  return KosDynNode_HAS_CAP(node, KOS_DYN_CAP_EFFECT);
}


/**
   A TRY goes back onto a chain: one that left while handling an
   exception, its slot FROZEN, puts it back on the thread and records
   what was handler-visible before it (kos_exc_slot_in, which leaves
   any other slot as it is). Callers: kos_dyn_enter.
*/
static void kos_dyntry_enter(KosContext *ctx, KosDynTry *node) {
  kos_exc_slot_in(ctx, KosDynTry_EXC(node));
}


/**
   A TRY leaves a chain: one that is handling an exception takes it
   off the handler-visible state into its slot and gives back the
   state it displaced when it consumed the raise (kos_exc_slot_out). A
   TRY that consumed nothing changes nothing. The free that follows a
   pop or a walk releases the exception the slot then holds; a TRY
   that rests with a generator's span, or is kept for a continuation,
   holds it for its enter. Callers: kos_dyn_leave, kos_dyn_pop_try.
*/
static void kos_dyntry_leave(KosContext *ctx, KosDynTry *node) {
  kos_exc_slot_out(ctx, KosDynTry_EXC(node));
}


/**
   A local signal is offered to a TRY at dyn_top. An enabled TRY
   takes a raise: the frame's operands are cleared, the pc moves to
   the handler, fixed from the extent table at push, and the region is
   disabled. The frame is added to the exception's traceback at the
   raising pc, as the boundary does when an exception leaves to
   Python, since the handler reads e.__traceback__. The slot takes
   what the thread showed, to give back when the region leaves, and
   the raise becomes the handled exception. Any other signal passes.
   Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dyntry_handle(
    KosContext *ctx,
    KosDynTry *node,
    KosXferEvent event,
    KosOpResult *out) {

  KosExcState raised;

  if (event != KOS_XFER_EVENT_RAISE)
    return KOS_HANDLE_PASS;
  if (! KosDynTry_ENABLED(node) || ! PyErr_Occurred()
      || ! KosContext_FRAME(ctx))
    return KOS_HANDLE_PASS;

  if (KosContext_StackClear(ctx) < 0) {
    *out = EVAL_FATAL();
    return KOS_HANDLE_ERROR;
  }
  SAYF("[try_local] CONSUMED region=TRY handler_pc=%u\n",
       (unsigned) kos_insn_pc(KosDynTry_HANDLER_PC(node)));
  KosContext_SET_PC(ctx, KosDynTry_HANDLER_PC(node));
  KosDynTry_ENABLED(node) = 0;

  KosExc_Init(&raised);
  kos_eval_note_crossed_frame(ctx);
  KosExc_TakeRaised(&raised);
  kos_exc_slot_displace(KosDynTry_EXC(node));
  KosDynNode_CAPS(node) |= KOS_DYN_CAP_EFFECT;
  KosExc_Install(&raised);

  *out = EVAL_REPROLOGUE();
  return KOS_HANDLE_CONSUMED;
}


/**
   Release the saved exception state; return TRY node to freelist.
*/
void kos_dyntry_free(KosDynTry *node) {
  KosExc_Clear(&KosDynTry_EXC(node)->saved);
  kos_dynnode_return_to_freelist((KosDynNode *) node);
}


static int dynnode_to_dict_try(KosDynNode *node, PyObject *data) {

  if (snapshot_set_uint(data, "handler_pc",
                        kos_insn_pc(KosDynTry_HANDLER_PC(
                            (KosDynTry *) node))) < 0)
    return -1;
  if (snapshot_set_int(data, "enabled",
                       KosDynTry_ENABLED((KosDynTry *) node)) < 0)
    return -1;
  return 0;
}


/**
   Push TRY as DYN_TOP. Callers: opcode PUSH_TRY.
*/
KosDynTry *kos_dyn_push_try(KosContext *ctx, KosOp *handler_pc) {
  KosDynTry *node = kos_dyntry_new(KosContext_DYN_TOP(ctx), handler_pc);
  if (! node)
    return NULL;
  if (kos_dyn_push(ctx, (KosDynNode *) node) < 0) {
    kos_dyntry_free(node);
    return NULL;
  }
  return node;
}


/**
   Pop the TRY that is the top of the chain. The caller passes the top
   as it read it, untested: an empty chain or another kind is refused
   here. Callers: opcode POP_TRY.
*/
int kos_dyn_pop_try(KosContext *ctx, KosDynTry *node) {
  if (! node) {
    PyErr_SetString(PyExc_RuntimeError, "POP_TRY: the chain is empty");
    return -1;
  }

  KOS_DYN_POP_REQUIRE_KIND(node, KOS_DYN_TRY, "POP_TRY", "TRY");
  {
    KosDynNode *parent = KosDynNode_PARENT((KosDynNode *) node);

    kos_dyntry_leave(ctx, node);
    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT((KosDynNode *) node) = NULL;
    kos_dyntry_free(node);
  }
  return 0;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_TRY: the saved exception state.
*/
static int dynnode_traverse_try(KosDynNode *node, visitproc visit, void *arg) {
  return KosExc_Traverse(&KosDynTry_EXC(node)->saved, visit, arg);
}


// The end.
