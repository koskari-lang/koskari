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
   its handler enabled or not, handling a raise or a control transfer
   or neither, and handling an exception or not, as the copy is.
   Callers: kos_dyn_node_same_phase.
*/
static int kos_dynfinally_same_phase(
    KosDynFinally *live,
    KosDynFinally *tmpl) {

  return KosDynFinally_ENABLED(live) == KosDynFinally_ENABLED(tmpl)
      && KosDynFinally_HANDLING_RAISE(live)
         == KosDynFinally_HANDLING_RAISE(tmpl)
      && KosDynFinally_HANDLING_CONTROL(live)
         == KosDynFinally_HANDLING_CONTROL(tmpl)
      && (KosDynFinally_EXC(live)->state != KOS_EXC_NONE)
         == (KosDynFinally_EXC(tmpl)->state != KOS_EXC_NONE);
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
