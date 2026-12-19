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
  Included by dynchain.c. Continuation invocation: the transfer that
  attaches a copy of a captured chain at the call site.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === Continuation invocation === */


/**
   What a transfer to k needs before its goal is made: the seam, the
   template node the copy stops at, the number of GENs both chains hold
   below the seam, and a fresh clone of the template with the shape
   its clone recorded. For a delimited k the caller
   stays on the chain and the clone is attached on its dyn_top, every
   time; for an undelimited k the chain above the seam is replaced.
   Returns 0, or -1 with PyErr set and nothing to release.
*/
static int kos_invoke_prepare(
    KosContext *ctx,
    KosContinuation *k,
    KosDynNode **out_target,
    KosDynNode **out_seam,
    KosDynNode **out_tmpl_stop,
    unsigned *out_gens,
    KosCloneShape *out_shape) {

  if (! k) {
    PyErr_SetString(PyExc_RuntimeError, "NULL continuation");
    return -1;
  }

  /* Delimited k(value): the caller stays on the chain and the copy is
     attached above it, returning to it as a call does. Undelimited: the
     whole chain is replaced. */
  int is_delimited = KosContinuation_DELIMITED(k);

  /* Undelimited: the seam is the lowest common ancestor of the live
     chain and the template, matched by node id and by phase, so
     nothing at or below it leaves or re-enters, and only the template
     above its counterpart is attached; a live node that has moved on since
     the capture sits above the seam and is left and re-entered. */
  KosDynNode *seam = NULL;
  KosDynNode *tmpl_stop = NULL;
  unsigned frames = KosContinuation_FRAMES(k);
  unsigned gens = 0;
  unsigned top_depth;

  if (! is_delimited)
    kos_chain_common_ancestor(
        ctx, KosContinuation_CAPTURED_CHAIN(k), &seam, &tmpl_stop, &frames,
        &gens);

  /* The attached frames sit above the live frame, on the caller's
     dyn_top (delimited), or above the seam's frame (undelimited);
     refuse here, before anything
     moves, so RecursionError raises at the invoke site. */
  {
    KosDynNode *base = is_delimited
        ? (KosDynNode *) KosContext_FRAME(ctx) : seam;

    while (base && ! KosDynNode_IS_FRAME(base))
      base = KosDynNode_PARENT(base);
    if (kos_eval_check_frame_room(ctx, (KosDynFrame *) base, frames) < 0)
      return -1;
    top_depth = (base ? KosDynFrame_DEPTH(base) : 0u) + frames;
  }

  /* The attached segment is a fresh clone of the captured template, so
     each invoke instantiates the template anew (multi-shot, e.g.
     (sum (k 0) (k 1))); the template itself is never attached. A
     delimited copy's nodes are new instances; an undelimited one's
     keep the ids the seam and the restore records match by. The
     clone's one pass also numbers the copy's frames as they stand once
     attached, links their back links, and records the split points
     ATTACHING needs with the registers live at each. */
  KosDynNode *target = kos_dyn_clone_segment(
      KosContinuation_CAPTURED_CHAIN(k), tmpl_stop, is_delimited, 1,
      top_depth, NULL, out_shape);
  if (! target && KosContinuation_CAPTURED_CHAIN(k) != tmpl_stop) {
    if (! PyErr_Occurred())
      PyErr_SetString(PyExc_RuntimeError,
                      "continuation template clone failed without PyErr");
    return -1;
  }
  /* the copy's bottom sits on tmpl_stop, a template node: unlink it, so
     the copy holds nothing of the template, and ATTACHING links it to
     the seam */
  if (target)
    KosDynNode_PARENT(out_shape->bottom) = NULL;

  /* no frame stays below an undelimited copy of the whole chain: its
     root takes the place of the live root, in demand as that one is
     when the run is (ATTACHING settles the frames above it) */
  if (! is_delimited && ! seam && out_shape->open_frame) {
    KosDynNode *root = (KosDynNode *) KosContext_FRAME(ctx);

    for (KosDynNode *node = root; node; node = KosDynNode_PARENT(node))
      if (KosDynNode_IS_FRAME(node))
        root = node;
    KosDynFrame_FLAGS(out_shape->open_frame) =
        (KosDynFrame_FLAGS(out_shape->open_frame)
         & ~KOS_FRAME_DEMAND_INHERITED)
        | (root ? KosDynFrame_FLAGS(root) & KOS_FRAME_DEMAND_INHERITED : 0u);
  }

  /* A delimited copy is whole frames ending in its prompt, attached on
     the caller's dyn_top: the body frame's copy returns to the caller
     as any callee does, so there is nothing to leave. */
  if (is_delimited)
    seam = KosContext_DYN_TOP(ctx);

  *out_target = target;
  *out_seam = seam;
  *out_tmpl_stop = tmpl_stop;
  *out_gens = gens;
  return 0;
}


/**
   Invoke k with value by pushing a transfer goal for the prologue to
   drive. See dynchain.h for the contract. Callers: the apply path in
   the raise walk, kos_call_continuation for an undelimited k.
*/
int kos_invoke_continuation(
    KosContext *ctx,
    KosContinuation *k,
    PyObject *value,
    PyObject *continuation_ref) {

  KosDynNode *target;
  KosDynNode *seam;
  KosDynNode *tmpl_stop;
  unsigned gens;
  KosCloneShape shape;
  KosXferGoal *goal;

  if (kos_invoke_prepare(
          ctx, k, &target, &seam, &tmpl_stop, &gens, &shape) < 0)
    return -1;

  goal = kos_xfer_goal_new(
      target, seam, value, KosContinuation_RESUME_PC(k), continuation_ref,
      0);
  if (! goal) {
    /* target is freed by kos_xfer_goal_new on failure */
    PyMem_Free(shape.pieces);
    return -1;
  }
  goal->shape = shape;
  if (tmpl_stop
      && kos_xfer_goal_capture_restore(
             goal, seam, tmpl_stop, gens != 0) < 0) {
    kos_xfer_goal_free(goal);
    return -1;
  }
  kos_xfer_goal_push(ctx, goal);
  return 0;
}


/**
   Call k with value from a call site. See dynchain.h for the contract.
   Callers: the continuation types' install.
*/
KosOpResult kos_call_continuation(
    KosContext *ctx,
    KosContinuation *k,
    PyObject *value,
    PyObject *continuation_ref) {

  KosDynNode *target;
  KosDynNode *seam;
  KosDynNode *tmpl_stop;
  unsigned gens;
  KosXferGoal goal;

  /* An undelimited k may take the calling frame off the chain, and the
     call site may still set that frame's resume once the install
     returns: its transfer waits for the prologue. */
  if (! k || ! KosContinuation_DELIMITED(k)) {
    if (kos_invoke_continuation(ctx, k, value, continuation_ref) < 0)
      return EVAL_RAISE();
    return EVAL_NORMAL();
  }

  /* A delimited k leaves nothing: the copy goes on above the calling
     frame, which stays where it is, so the transfer runs here. There
     is no template node to stop at and so nothing to restore. The
     clone records its shape in the goal directly. */
  if (kos_invoke_prepare(
          ctx, k, &target, &seam, &tmpl_stop, &gens, &goal.shape) < 0)
    return EVAL_RAISE();

  kos_xfer_goal_init(
      &goal, target, seam, value, KosContinuation_RESUME_PC(k),
      continuation_ref, 0);
  return kos_xfer_goal_run(ctx, &goal);
}


/**
   The lowest common ancestor of the live chain and a template: the
   top of the run of node pairs, matched by id and by phase, that
   reaches both roots. NULL on both sides when the roots differ.
   Call/cc clones keep their source's id, so an attached clone of this template
   counts as the same extent. The two tops are brought to one depth
   and walked to the roots together: a mismatch clears the pair in
   hand, a match records one when none is in hand, so what remains is
   the top of the root-anchored run. The template's frames are counted
   on the way down, and a match keeps the count of those above it.
   The GENs below the pair in hand are counted the same way and
   reported in *out_gens, 0 when there is no seam: the restore records
   the run beneath each.
*/
void kos_chain_common_ancestor(
    KosContext *ctx,
    KosDynNode *tmpl,
    KosDynNode **out_live,
    KosDynNode **out_tmpl,
    unsigned *out_frames,
    unsigned *out_gens) {

  size_t n_live = 0;
  size_t n_tmpl = 0;
  unsigned frames = 0;
  unsigned above = 0;
  unsigned gens = 0;
  KosDynNode *live = KosContext_DYN_TOP(ctx);
  KosDynNode *node;

  *out_live = NULL;
  *out_tmpl = NULL;
  for (node = live; node; node = KosDynNode_PARENT(node))
    n_live++;
  for (node = tmpl; node; node = KosDynNode_PARENT(node))
    n_tmpl++;

  for (; n_live > n_tmpl; n_live--)
    live = KosDynNode_PARENT(live);
  for (; n_tmpl > n_live; n_tmpl--) {
    if (KosDynNode_IS_FRAME(tmpl))
      frames++;
    tmpl = KosDynNode_PARENT(tmpl);
  }

  for (; live; live = KosDynNode_PARENT(live), tmpl = KosDynNode_PARENT(tmpl)) {
    if (kos_dynnode_id(live) != kos_dynnode_id(tmpl)
        || ! kos_dyn_node_same_phase(live, tmpl)) {
      *out_live = NULL;
      *out_tmpl = NULL;
    } else if (! *out_live) {
      *out_live = live;
      *out_tmpl = tmpl;
      above = frames;
      gens = 0;
    } else if (KosDynNode_IS_GEN(live)) {
      gens++;
    }
    if (KosDynNode_IS_FRAME(tmpl))
      frames++;
  }
  *out_frames = *out_tmpl ? above : frames;
  *out_gens = *out_tmpl ? gens : 0;
}


// The end.
