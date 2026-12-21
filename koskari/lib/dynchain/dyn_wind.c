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
  Included by dynchain.c. The KOS_DYN_WIND node: a dynamic-wind extent
  with its before and after asides.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynWind implementation === */


/**
   Allocate dynamic-wind node over the code and row of its PUSH_WIND.
   Callers: kos_dyn_push_wind.
*/
KosDynWind *kos_dynwind_new(
    KosDynNode *parent,
    KosCode *code,
    const KosExtra *row) {

  KosDynWind *wind = kos_dynnode_alloc(KOS_DYN_WIND);
  if (! wind)
    return NULL;

  kos_dynnode_init(wind, KOS_DYN_WIND, parent,
                   0);
  Py_XINCREF(code);
  KosDynWind_CODE(wind) = code;  /* owned */
  KosDynWind_ROW(wind) = row;
  KosDynWind_OB(wind)->kind = KOS_OB_NONE;
  KosDynWind_ENTERED(wind) = 0;
  KosDynWind_PHASE(wind) = KOS_EXTENT_IDLE;
  kos_exc_slot_init(KosDynWind_EXC(wind));
  return wind;
}


/**
   The copy of a live WIND that a continuation's template holds: the
   code and the row, not entered, with nothing stored. A WIND whose
   body runs is copied idle. One whose before or after segment is in
   flight is copied in that phase as a dud (KOS_DYNF_DUD): the
   segment's return belongs to the live node's one run, so the copy
   cannot go back onto a chain, and its enter raises. Callers:
   kos_dyn_capture.
*/
static KosDynWind *kos_dynwind_capture(KosDynWind *wind) {
  if (! wind)
    return NULL;

  KosDynWind *clone = kos_dynnode_clone_base(wind);
  if (! clone)
    return NULL;

  Py_XINCREF(KosDynWind_CODE(wind));
  KosDynWind_CODE(clone) = KosDynWind_CODE(wind);  /* owned */
  KosDynWind_ROW(clone) = KosDynWind_ROW(wind);
  KosDynWind_OB(clone)->kind = KOS_OB_NONE;
  KosDynWind_ENTERED(clone) = 0;
  if (KosDynWind_PHASE(wind) == KOS_EXTENT_ENTERING
      || KosDynWind_PHASE(wind) == KOS_EXTENT_LEAVING) {
    KosDynWind_PHASE(clone) = KosDynWind_PHASE(wind);
    KosDynNode_FLAGS(clone) |= KOS_DYNF_DUD;
  } else {
    KosDynWind_PHASE(clone) = KOS_EXTENT_IDLE;
  }
  kos_exc_slot_init(KosDynWind_EXC(clone));
  return clone;
}


/**
   The copy of a template's WIND that an application attaches: the
   code and the row, not entered, with nothing stored. An idle one is
   copied idle, and the transfer runs its before segment as it enters
   the copy (kos_dynwind_enter). A dud is copied in the phase it
   holds, the flag with the node's others, and that enter raises.
   Callers: kos_dyn_apply.
*/
static KosDynWind *kos_dynwind_apply(KosDynWind *wind) {
  if (! wind)
    return NULL;

  KosDynWind *clone = kos_dynnode_clone_base(wind);
  if (! clone)
    return NULL;

  Py_XINCREF(KosDynWind_CODE(wind));
  KosDynWind_CODE(clone) = KosDynWind_CODE(wind);  /* owned */
  KosDynWind_ROW(clone) = KosDynWind_ROW(wind);
  KosDynWind_OB(clone)->kind = KOS_OB_NONE;
  KosDynWind_ENTERED(clone) = 0;
  KosDynWind_PHASE(clone) = (KosDynNode_FLAGS(wind) & KOS_DYNF_DUD)
      ? KosDynWind_PHASE(wind) : KOS_EXTENT_IDLE;
  kos_exc_slot_init(KosDynWind_EXC(clone));
  return clone;
}


/**
   DECREF the code, release what the node holds for after its leave and
   the handled state its after segment displaced; return to freelist.
*/
void kos_dynwind_free(KosDynWind *wind) {
  if (! wind)
    return;

  Py_CLEAR(KosDynWind_CODE(wind));
  KosDynWind_ROW(wind) = NULL;
  kos_dyn_ob_clear(KosDynWind_OB(wind));
  KosExc_Clear(&KosDynWind_EXC(wind)->saved);
  kos_dynnode_return_to_freelist(wind);
}


static int dynnode_to_dict_wind(KosDynNode *node, PyObject *data) {

  if (snapshot_set_int(data, "entered", KosDynWind_ENTERED((KosDynWind *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "phase", (int) KosDynWind_PHASE((KosDynWind *) node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "code",
      (PyObject *) KosDynWind_CODE((KosDynWind *) node)) < 0)
    return -1;
  if (snapshot_set_int(data, "obligation",
      (int) KosDynWind_OB((KosDynWind *) node)->kind) < 0)
    return -1;
  return 0;
}


/**
   Run segment, an aside, in a frame above the wind, which is dyn_top,
   the namespace live at its PUSH_WIND being the one it is run in. The
   phase has already been set to the pending value by the caller; the
   segment's return settles it.

   :return: EVAL_REPROLOGUE with the segment's frame installed, or
     EVAL_RAISE
*/
static KosOpResult kos_dyn_wind_fire(
    KosContext *ctx,
    KosDynWind *node,
    KosCode *segment) {

  if (! kos_dyn_push_aside(ctx, segment, KosDynNode_NS(node)))
    return EVAL_RAISE();
  return EVAL_REPROLOGUE();
}


/**
   The enter call: the before segment, when the wind has one. See
   kos_dynwind_enter.
*/
KosOpResult kos_dyn_wind_call_enter(KosContext *ctx, KosDynWind *node) {

  if (! KosDynWind_BEFORE(node)) {
    KosDynWind_ENTERED(node) = 1;
    return EVAL_NORMAL();
  }

  KosDynWind_PHASE(node) = KOS_EXTENT_ENTERING;
  return kos_dyn_wind_fire(ctx, node, KosDynWind_BEFORE(node));
}


/**
   The leave call: the after segment, when the wind has one. The body
   result is not delivered here; the unlink does that after the node
   is gone.

   An exception in flight is stored on the node before the segment is
   run, so the segment runs with none pending, as a with's __exit__
   call stores it: the unlink raises it again once the segment is
   done, or chains it under whatever the segment, or the attempt to
   run it, raised. The segment runs as that exception's handler, and
   the state it displaced is given back when the segment is done
   (kos_dynwind_settle) or its call is dead (kos_dynwind_leave).
   A wind with no after segment runs nothing, and the exception stays
   pending.
*/
static KosOpResult kos_dyn_wind_call_leave(KosContext *ctx, KosDynWind *node) {

  if (! KosDynWind_AFTER(node)) {
    KosDynWind_PHASE(node) = KOS_EXTENT_LEFT;
    return EVAL_NORMAL();
  }

  if (kos_dyn_ob_take_raised((KosDynNode *) node) < 0)
    return EVAL_RAISE();
  kos_dyn_ob_handle(KosDynWind_OB(node), KosDynWind_EXC(node));

  KosDynWind_PHASE(node) = KOS_EXTENT_LEAVING;
  return kos_dyn_wind_fire(ctx, node, KosDynWind_AFTER(node));
}


/**
   A segment returned; its result, which nothing reads, is staged or
   is the top of the live block.
*/
static int kos_dyn_wind_call_done(KosContext *ctx) {

  PyObject *val = kos_dyn_take_staged_result(ctx);

  if (val) {
    Py_DECREF(val);
  } else if (KosContext_BLOCK(ctx) && *KosContext_BLOCK(ctx)
             && KosSegment_LEN(*KosContext_BLOCK(ctx))) {
    val = KosContext_StackPopRef(ctx);
    if (! val)
      return -1;
    Py_DECREF(val);
  }
  return 0;
}


/**
   Whether a live WIND is in the phase a template copy records. An
   idle copy is not entered, for the transfer that attaches a copy of
   it to enter, so the live one matches only while its body runs; one
   that never ran a before segment matches no idle copy. A dud was
   copied with a segment in flight, and matches the live node while
   that same segment is: a continuation applied from inside the
   segment it was captured in has its seam at or above the node, which
   is then neither left nor entered. Whether the segment in flight is
   that call or a later one is the seam search's to tell
   (kos_chain_common_ancestor). Callers: kos_dyn_node_same_phase.
*/
static int kos_dynwind_same_phase(KosDynWind *live, KosDynWind *tmpl) {

  if (KosDynNode_FLAGS(tmpl) & KOS_DYNF_DUD)
    return KosDynWind_PHASE(live) == KosDynWind_PHASE(tmpl);

  return KosDynWind_ENTERED(live)
      && KosDynWind_PHASE(live) == KOS_EXTENT_IDLE
      && KosDynWind_BEFORE(live);
}


/**
   A WIND is entered: its before segment runs, once. One already
   entered, or left, has nothing to run. One whose before segment is
   in flight has that call's frame above it. A dud, the copy of a WIND
   captured with a segment in flight, cannot go on: the continuation
   is refused here, by the segment. Callers: kos_dyn_enter.
*/
static KosOpResult kos_dynwind_enter(KosContext *ctx, KosDynWind *node) {

  if (unlikely(KosDynNode_FLAGS(node) & KOS_DYNF_DUD)) {
    kos_raise_prompt_unreachable(
        NULL, "apply",
        KosDynWind_PHASE(node) == KOS_EXTENT_ENTERING ? "before" : "after",
        "cannot apply a continuation captured inside a dyn-wind whose"
        " %s segment was in flight");
    return EVAL_RAISE();
  }

  if (KosDynWind_PHASE(node) == KOS_EXTENT_LEFT || KosDynWind_ENTERED(node))
    return EVAL_NORMAL();
  if (KosDynWind_PHASE(node) == KOS_EXTENT_ENTERING)
    return EVAL_REPROLOGUE();

  return kos_dyn_wind_call_enter(ctx, node);
}


/**
   A WIND is left, as dyn_top: its after segment runs. One already
   left has nothing to run, and one never entered runs nothing: a copy
   a transfer attached and has not yet entered arrives that way. A
   segment in flight sat in a frame above the node; the node is
   dyn_top, so that frame is gone (it raised, or a walk crossed it)
   and the call is dead: an after segment gives back the
   handler-visible state it displaced, and what the node stored stays
   for the unlink to chain or discard. Callers: kos_dyn_leave.
*/
static KosOpResult kos_dynwind_leave(KosContext *ctx, KosDynWind *node) {

  switch (KosDynWind_PHASE(node)) {
    case KOS_EXTENT_LEFT:
      return EVAL_NORMAL();

    case KOS_EXTENT_ENTERING:
    case KOS_EXTENT_LEAVING:
      kos_exc_slot_leave(KosDynWind_EXC(node));
      KosDynWind_PHASE(node) = KOS_EXTENT_LEFT;
      return EVAL_NORMAL();

    default:
      break;
  }

  if (! KosDynWind_ENTERED(node)) {
    KosDynWind_PHASE(node) = KOS_EXTENT_LEFT;
    return EVAL_NORMAL();
  }

  return kos_dyn_wind_call_leave(ctx, node);
}


/**
   The segment a WIND's enter or leave started has returned: the phase
   advances, and an after segment is done handling the exception it
   ran under. Callers: kos_dyn_settle.

   :return: 0, or -1 with the error set
*/
static int kos_dynwind_settle(KosContext *ctx, KosDynWind *node) {

  switch (KosDynWind_PHASE(node)) {
    case KOS_EXTENT_ENTERING:
      if (kos_dyn_wind_call_done(ctx) < 0)
        return -1;
      KosDynWind_ENTERED(node) = 1;
      KosDynWind_PHASE(node) = KOS_EXTENT_IDLE;
      return 0;

    case KOS_EXTENT_LEAVING:
      if (kos_dyn_wind_call_done(ctx) < 0)
        return -1;
      kos_exc_slot_leave(KosDynWind_EXC(node));
      KosDynWind_PHASE(node) = KOS_EXTENT_LEFT;
      return 0;

    default:
      return 0;
  }
}


/**
   Allocate and link wind as DYN_TOP (caller runs wind enter separately in
   some paths). Callers: opcode PUSH_WIND.
*/
KosDynWind *kos_dyn_push_wind(
    KosContext *ctx,
    KosCode *code,
    const KosExtra *row) {

  KosDynWind *wind = kos_dynwind_new(KosContext_DYN_TOP(ctx), code, row);
  if (! wind)
    return NULL;

  if (kos_dyn_push(ctx, (KosDynNode *) wind) < 0) {
    kos_dynwind_free(wind);
    return NULL;
  }
  return wind;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_WIND: visit the code, the handled state its
   after segment displaced, and what the node holds for after its
   leave.
*/
static int dynnode_traverse_wind(KosDynNode *node, visitproc visit, void *arg) {
  KosDynWind *wind = (KosDynWind *) node;
  int res;

  Py_VISIT(KosDynWind_CODE(wind));
  res = KosExc_Traverse(&KosDynWind_EXC(wind)->saved, visit, arg);
  if (res)
    return res;
  return kos_dyn_ob_traverse(KosDynWind_OB(wind), visit, arg);
}


// The end.
