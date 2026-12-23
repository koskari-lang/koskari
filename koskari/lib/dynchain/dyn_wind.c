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
  kos_dynnode_use_inline_segment(wind);
  return wind;
}


/* Whether a WIND's before or after segment is in flight */
static inline int kos_dynwind_in_flight(const KosDynWind *wind) {
  return KosDynWind_PHASE(wind) == KOS_EXTENT_ENTERING
      || KosDynWind_PHASE(wind) == KOS_EXTENT_LEAVING;
}


/**
   The copy of a live WIND that a continuation's template holds: the
   code and the row. A WIND whose body runs is copied idle: not
   entered, with nothing stored.

   One whose before or after segment is in flight is copied whole: its
   phase, whether it is entered, what it stored for after its leave by
   references of the copy's own, and the exception its after segment
   is handling, which the copy holds at rest (kos_exc_slot_capture),
   handled giving the exception and taking what the segment displaced.
   The segment's frame is copied above it, and returns into the copy.
   A segment a transfer or a generator's winding runs, a goal waiting
   on the node (KOS_DYNF_GOAL_WAIT), returns to that goal, which is no
   part of the continuation: that copy is a dud (KOS_DYNF_DUD), and
   its enter raises. Callers: kos_dyn_capture.
*/
static KosDynWind *kos_dynwind_capture(
    KosDynWind *wind,
    KosExcState *handled) {

  KosDynWind *clone = kos_dynnode_clone_base(wind);
  if (! clone)
    return NULL;

  Py_XINCREF(KosDynWind_CODE(wind));
  KosDynWind_CODE(clone) = KosDynWind_CODE(wind);  /* owned */
  KosDynWind_ROW(clone) = KosDynWind_ROW(wind);
  KosDynWind_OB(clone)->kind = KOS_OB_NONE;

  if (kos_dynwind_in_flight(wind)) {
    KosDynWind_ENTERED(clone) = KosDynWind_ENTERED(wind);
    KosDynWind_PHASE(clone) = KosDynWind_PHASE(wind);
    kos_dyn_ob_copy(KosDynWind_OB(clone), KosDynWind_OB(wind));
    kos_exc_slot_copy(KosDynWind_EXC(clone), KosDynWind_EXC(wind));
    kos_exc_slot_capture(KosDynWind_EXC(clone), handled);
    if (KosDynNode_FLAGS(wind) & KOS_DYNF_GOAL_WAIT)
      KosDynNode_FLAGS(clone) |= KOS_DYNF_DUD;
  } else {
    KosDynWind_ENTERED(clone) = 0;
    KosDynWind_PHASE(clone) = KOS_EXTENT_IDLE;
    kos_exc_slot_init(KosDynWind_EXC(clone));
  }
  return clone;
}


/**
   The copy of a template's WIND that an application attaches: the
   code and the row. An idle one, or one kept after it left, is copied
   idle: not entered, with nothing stored, and the transfer runs its
   before segment as it enters the copy (kos_dynwind_enter). One held
   with a segment in flight is copied whole: its phase, whether it is
   entered, what it stored by references of the copy's own, and the
   exception at rest in its slot, which that enter puts back on the
   thread. A dud's flag is copied with the node's others, and that
   enter raises. Callers: kos_dyn_apply.
*/
static KosDynWind *kos_dynwind_apply(KosDynWind *wind) {

  KosDynWind *clone = kos_dynnode_clone_base(wind);
  if (! clone)
    return NULL;

  Py_XINCREF(KosDynWind_CODE(wind));
  KosDynWind_CODE(clone) = KosDynWind_CODE(wind);  /* owned */
  KosDynWind_ROW(clone) = KosDynWind_ROW(wind);
  KosDynWind_OB(clone)->kind = KOS_OB_NONE;

  if (kos_dynwind_in_flight(wind)) {
    KosDynWind_ENTERED(clone) = KosDynWind_ENTERED(wind);
    KosDynWind_PHASE(clone) = KosDynWind_PHASE(wind);
    kos_dyn_ob_copy(KosDynWind_OB(clone), KosDynWind_OB(wind));
    kos_exc_slot_copy(KosDynWind_EXC(clone), KosDynWind_EXC(wind));
  } else {
    KosDynWind_ENTERED(clone) = 0;
    KosDynWind_PHASE(clone) = KOS_EXTENT_IDLE;
    kos_exc_slot_init(KosDynWind_EXC(clone));
  }
  return clone;
}


/**
   A WIND off the chain becomes a node of a continuation's template.
   One that left holds nothing more. One whose segment is in flight
   holds its phase, what it stored and the exception its after segment
   is handling, at rest in its slot since its leave
   (kos_dynwind_leave), as its capture's copy would. One a goal waits
   on is a dud: the segment returns to that goal, which is no part of
   the continuation. Either way the goal's wait on the node
   (KOS_DYNF_GOAL_WAIT) is over. Callers: kos_dyn_keep_node.
*/
static void kos_dynwind_keep(KosDynWind *wind) {

  if (kos_dynwind_in_flight(wind)
      && (KosDynNode_FLAGS(wind) & KOS_DYNF_GOAL_WAIT))
    KosDynNode_FLAGS(wind) |= KOS_DYNF_DUD;
  KosDynNode_FLAGS(wind) &= ~KOS_DYNF_GOAL_WAIT;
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
   The enter call: the before segment, when the wind has one. The
   segment, an aside, runs in a frame above the wind, which is
   dyn_top, in the namespace live at its PUSH_WIND, and its return
   finishes the enter. A segment whose frame could not be installed
   runs nothing, and the wind is as it was, not entered and with no
   call in flight. See kos_dynwind_enter.

   :return: EVAL_NORMAL with no before segment, EVAL_REPROLOGUE with
     the segment's frame installed, or EVAL_RAISE
*/
KosOpResult kos_dyn_wind_call_enter(KosContext *ctx, KosDynWind *node) {

  if (! KosDynWind_BEFORE(node)) {
    KosDynWind_ENTERED(node) = 1;
    return EVAL_NORMAL();
  }

  KosDynWind_PHASE(node) = KOS_EXTENT_ENTERING;
  if (! kos_dyn_push_aside(
          ctx, KosDynWind_BEFORE(node), KosDynNode_NS(node))) {
    KosDynWind_PHASE(node) = KOS_EXTENT_IDLE;
    return EVAL_RAISE();
  }
  return EVAL_REPROLOGUE();
}


/**
   The leave call: the after segment, when the wind has one, run as
   the before segment is, its return finishing the leave. The body
   result is not delivered here; the unlink does that after the node
   is gone.

   An exception in flight is stored on the node before the segment is
   run, so the segment runs with none pending, as a with's __exit__
   call stores it: the unlink raises it again once the segment is
   done, or chains it under whatever the segment, or the attempt to
   run it, raised. The segment runs as that exception's handler, and
   the state it displaced is given back when the segment is done
   (kos_dynwind_return_into, by kos_exc_slot_leave), or goes back as
   the node is asked to leave with the segment in flight
   (kos_dynwind_leave).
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
  kos_dyn_ob_handle((KosDynNode *) node, KosDynWind_OB(node),
                    KosDynWind_EXC(node));

  KosDynWind_PHASE(node) = KOS_EXTENT_LEAVING;
  if (! kos_dyn_push_aside(
          ctx, KosDynWind_AFTER(node), KosDynNode_NS(node)))
    return EVAL_RAISE();
  return EVAL_REPROLOGUE();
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
   that never ran a before segment matches no idle copy. A copy made
   with a segment in flight is of one call of that segment, and the
   live node may have that call or a later one in flight. The node
   records the phase and not the call, whose frames stand above it:
   in one phase the two are one call where the pair above them
   matches (KOS_SAME_PHASE_IF_ABOVE_MATCHES). A continuation applied
   from inside the segment it was captured in then has its seam above
   the node, which is neither left nor entered. Callers:
   kos_dyn_node_same_phase.
*/
static KosSamePhase kos_dynwind_same_phase(
    KosDynWind *live,
    KosDynWind *tmpl) {

  if (kos_dynwind_in_flight(tmpl))
    return KosDynWind_PHASE(live) == KosDynWind_PHASE(tmpl)
        ? KOS_SAME_PHASE_IF_ABOVE_MATCHES : KOS_SAME_PHASE_NO;

  return KosDynWind_ENTERED(live)
      && KosDynWind_PHASE(live) == KOS_EXTENT_IDLE
      && KosDynWind_BEFORE(live)
      ? KOS_SAME_PHASE_YES : KOS_SAME_PHASE_NO;
}


/**
   Whether a WIND's enter has anything to do: always. One never
   entered runs its before segment, a copy made with a segment in
   flight puts back what that segment handles, and a dud refuses.
   Callers: kos_dyn_node_has_enter.
*/
static int kos_dynwind_has_enter(KosDynWind *node) {
  (void) node;
  return 1;
}


/**
   A WIND is entered: its before segment runs, once. One already
   entered, or left, has nothing to run. One a goal waits on has its
   before segment's frame above it. A copy made with a segment in
   flight runs nothing: the segment's frame goes on above it and
   returns into it, and the exception an after segment was handling
   goes back on the thread (kos_exc_slot_in). A dud, the copy of a
   WIND whose segment a transfer ran, cannot go on: the continuation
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

  if (kos_dynwind_in_flight(node)
      && ! (KosDynNode_FLAGS(node) & KOS_DYNF_GOAL_WAIT)) {
    kos_exc_slot_in(ctx, KosDynWind_EXC(node));
    return EVAL_NORMAL();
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
   a transfer attached and has not yet entered arrives that way.

   One with a segment in flight runs nothing either: the enter or the
   leave that segment belongs to is the segment's to finish
   (kos_dynwind_return_into). The exception an after segment is
   handling comes off the thread into the node's slot and the state it
   displaced goes back (kos_exc_slot_out), as a TRY's does, and the
   node keeps its phase and what it stored. The same leave serves a
   node that is then freed, the segment's frame gone and what it
   stored the unlink's to chain or discard, and one that is kept with
   the segment's frame kept above it, which a copy's enter puts back
   as it was (kos_dynwind_enter). Callers: kos_dyn_leave.
*/
static KosOpResult kos_dynwind_leave(KosContext *ctx, KosDynWind *node) {

  switch (KosDynWind_PHASE(node)) {
    case KOS_EXTENT_LEFT:
      return EVAL_NORMAL();

    case KOS_EXTENT_ENTERING:
    case KOS_EXTENT_LEAVING:
      kos_exc_slot_out(ctx, KosDynWind_EXC(node));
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
   A WIND at dyn_top leaves the chain. Its leave runs first
   (kos_dynwind_leave), and an after segment that leave started
   answers with the node in place: the segment's return finishes the
   leave (kos_dynwind_return_into) and the unlink is asked again.
   Otherwise the node is taken off the chain and freed, and what it
   stored goes on (kos_dyn_ob_resume): the body value onto the
   revealed block, a stored exception raised again or chained, a
   stored return to out_return. Callers: kos_dyn_unlink_top.
*/
static KosOpResult kos_dynwind_unlink(
    KosContext *ctx,
    KosDynWind *node,
    KosXferEvent ev,
    KosObligation *out_return) {

  KosObligation ob;
  KosOpResult r = kos_dynwind_leave(ctx, node);

  if (r.kind != KOS_RES_NORMAL)
    return r;

  ob = *KosDynWind_OB(node);
  KosDynWind_OB(node)->kind = KOS_OB_NONE;
  kos_dyn_free_top(ctx, (KosDynNode *) node);
  return kos_dyn_ob_resume(ctx, &ob, ev, out_return);
}


/**
   A raise is offered to a WIND at dyn_top. One whose body was running
   takes it: the exception goes onto the node and the after segment
   runs as its handler (kos_dyn_wind_call_leave), the walk ending with
   that segment to run. The segment's return finishes the leave, and
   the node's own unlink raises the exception again
   (kos_dynwind_unlink). Any other WIND passes, and the walk pops it:
   one never entered, one with no after segment, one with a segment
   already in flight, and one whose after segment could not be
   started, that failure in flight over the exception the node took.
   Any other signal passes. Callers: kos_dyn_handle.
*/
static KosHandleResult kos_dynwind_handle(
    KosContext *ctx,
    KosDynWind *node,
    KosXferEvent event,
    KosOpResult *out) {

  KosOpResult r;

  if (event != KOS_XFER_EVENT_RAISE)
    return KOS_HANDLE_PASS;

  r = kos_dynwind_leave(ctx, node);
  if (r.kind == KOS_RES_NORMAL || r.kind == KOS_RES_RAISE)
    return KOS_HANDLE_PASS;

  *out = r;
  return KOS_HANDLE_CONSUMED;
}


/**
   The before segment a WIND's enter started has returned: the WIND is
   entered.

   :return: 0, or -1 with the error set
*/
static int kos_dynwind_finish_enter(KosContext *ctx, KosDynWind *node) {

  if (kos_dyn_wind_call_done(ctx) < 0)
    return -1;

  KosDynWind_ENTERED(node) = 1;
  KosDynWind_PHASE(node) = KOS_EXTENT_IDLE;
  return 0;
}


/**
   The after segment a WIND's leave started has returned: it is done
   handling the exception it ran under, and the WIND is left.

   :return: 1, or -1 with the error set
*/
static int kos_dynwind_finish_leave(KosContext *ctx, KosDynWind *node) {

  if (kos_dyn_wind_call_done(ctx) < 0)
    return -1;

  kos_exc_slot_leave((KosDynNode *) node, KosDynWind_EXC(node));
  KosDynWind_PHASE(node) = KOS_EXTENT_LEFT;
  return 1;
}


/**
   The segment a WIND's enter or leave started returns into the node:
   the enter or the leave it belongs to is finished. Callers:
   kos_dyn_return_into.

   :return: 1 when a leave finished, else 0; -1 with the error set
*/
static int kos_dynwind_return_into(KosContext *ctx, KosDynWind *node) {

  switch (KosDynWind_PHASE(node)) {
    case KOS_EXTENT_ENTERING:
      return kos_dynwind_finish_enter(ctx, node);
    case KOS_EXTENT_LEAVING:
      return kos_dynwind_finish_leave(ctx, node);
    default:
      return 0;
  }
}


/**
   A WIND a generator's step wound out stays on the span that rests:
   it stands as one never entered, so the next step's enter runs the
   before segment and a span dropped while it rests runs nothing. A
   segment in flight is dead, its frame gone with the winding that
   failed: the handler-visible state it displaced goes back, or went
   back already when the node was asked to leave, and the exception
   it was handling is the node's no longer (kos_exc_slot_leave). What
   the node stored stays. Callers: kos_dyn_wound_out.
*/
static void kos_dynwind_wound_out(KosDynWind *node) {

  if (kos_dynwind_in_flight(node))
    kos_exc_slot_leave((KosDynNode *) node, KosDynWind_EXC(node));
  KosDynWind_PHASE(node) = KOS_EXTENT_IDLE;
  KosDynWind_ENTERED(node) = 0;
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

  kos_dyn_push(ctx, (KosDynNode *) wind);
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
