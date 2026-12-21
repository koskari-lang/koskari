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
   Debug cross-check (KOS_DEBUG_PATCH_DYN_CACHES): compare the seam
   kos_chain_common_ancestor found against the reference search, which
   pairs the two chains by their distance from the root and compares
   every pair, and raise SystemError on drift. Compiles to nothing in
   normal builds.
*/
#if KOS_DEBUG_PATCH_DYN_CACHES
static int kos_chain_seam_debug_check(
    KosContext *ctx,
    KosDynNode *tmpl,
    KosDynNode *expect_live,
    KosDynNode *expect_tmpl,
    unsigned expect_frames,
    unsigned expect_gens) {

  size_t n_live = 0;
  size_t n_tmpl = 0;
  unsigned frames = 0;
  unsigned above = 0;
  unsigned gens = 0;
  KosDynNode *live = KosContext_DYN_TOP(ctx);
  KosDynNode *seam = NULL;
  KosDynNode *stop = NULL;
  KosDynNode *node;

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

  for (; live;
       live = KosDynNode_PARENT(live), tmpl = KosDynNode_PARENT(tmpl)) {
    if (kos_dynnode_id(live) != kos_dynnode_id(tmpl)
        || ! kos_dyn_node_same_phase(live, tmpl)
        || (! seam && kos_dyn_extent_in_flight(tmpl))) {
      seam = NULL;
      stop = NULL;
    } else if (! seam) {
      seam = live;
      stop = tmpl;
      above = frames;
      gens = 0;
    } else if (KosDynNode_IS_GEN(live)) {
      gens++;
    }
    if (KosDynNode_IS_FRAME(tmpl))
      frames++;
  }

  if (seam != expect_live || stop != expect_tmpl
      || (stop ? above : frames) != expect_frames
      || (stop ? gens : 0u) != expect_gens) {
    PyErr_SetString(PyExc_SystemError, "seam drift vs reference search");
    return -1;
  }
  return 0;
}
#define KOS_DYN_DEBUG_CHECK_SEAM(...) kos_chain_seam_debug_check(__VA_ARGS__)
#else
#define KOS_DYN_DEBUG_CHECK_SEAM(...) 0
#endif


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

  if (! is_delimited) {
    kos_chain_common_ancestor(
        ctx, KosContinuation_CAPTURED_CHAIN(k), &seam, &tmpl_stop, &frames,
        &gens);
    if (KOS_DYN_DEBUG_CHECK_SEAM(
            ctx, KosContinuation_CAPTURED_CHAIN(k), seam, tmpl_stop, frames,
            gens) < 0)
      return -1;
  }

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
   The frame at or below node, or NULL past the root, with the number
   of nodes from node down to it in *above. A step of the seam search.
*/
static KosDynNode *seam_frame_below(KosDynNode *node, size_t *above) {

  size_t count = 0;

  for (; node && ! KosDynNode_IS_FRAME(node); node = KosDynNode_PARENT(node))
    count++;
  *above = count;
  return node;
}


/**
   Whether a live node and a template node are one extent in one
   phase. A live node whose id is not minted yet is no template's, and
   is not given one. A step of the seam search.
*/
static inline int seam_pair_matches(KosDynNode *live, KosDynNode *tmpl) {

  return KosDynNode_NODE_ID(live)
      && KosDynNode_NODE_ID(live) == KosDynNode_NODE_ID(tmpl)
      && kos_dyn_node_same_phase(live, tmpl);
}


/**
   Whether the chains below a matched pair mirror each other down to
   both roots. Only a skip-bit node or the parent of a GEN can differ
   below a match (see kos_chain_common_ancestor), so the two are walked
   by their skip links, and from a GEN to its parent. Returns 1 with
   the number of GENs below the pair in *gens, or 0 with the highest
   pair the seam can still be at in *resume_live and *resume_tmpl: a
   pair that does not match, or the parents of the last pair when one
   chain ends there and the other goes on. A step of the seam search.
*/
static int seam_mirrors_below(
    KosDynNode *live,
    KosDynNode *tmpl,
    unsigned *gens,
    KosDynNode **resume_live,
    KosDynNode **resume_tmpl) {

  unsigned count = 0;

  for (;;) {
    KosDynNode *next_live;
    KosDynNode *next_tmpl;

    if (KosDynNode_IS_GEN(live)) {
      count++;
      next_live = KosDynNode_PARENT(live);
      next_tmpl = KosDynNode_PARENT(tmpl);
    } else {
      next_live = KosDynNode_SKIP(live);
      next_tmpl = KosDynNode_SKIP(tmpl);
    }

    if (! next_live || ! next_tmpl) {
      if (! next_live && ! next_tmpl) {
        *gens = count;
        return 1;
      }
      *resume_live = KosDynNode_PARENT(live);
      *resume_tmpl = KosDynNode_PARENT(tmpl);
      return 0;
    }
    if (! seam_pair_matches(next_live, next_tmpl)) {
      *resume_live = next_live;
      *resume_tmpl = next_tmpl;
      return 0;
    }
    live = next_live;
    tmpl = next_tmpl;
  }
}


/**
   The lowest common ancestor of the live chain and a template: the
   top of the run of node pairs, matched by id and by phase, that
   reaches both roots. NULL on both sides when the roots differ.
   Call/cc clones keep their source's id, so an attached clone of this
   template counts as the same extent.

   A template node caught with its thunk in flight matches a live node
   in that phase, and the two are one call only when the frames above
   them, the thunk's own, are a pair too. So such a node is never the
   top of the run: there the live thunk is a later call of the same
   node, which the transfer leaves, and the template's copy goes on in
   its place with what it stored for its own call, or is refused
   where it would be entered when it is a dud (KOS_DYNF_DUD).

   The search rests on three facts. Every live frame's depth is the
   number of frames from it to its root, and a template frame keeps
   its source's. A live node and a template node of one id that is
   not a GEN have parents of one id, or none: a node's parent is set
   once, when it is linked, and a copy is linked where its template
   stood, while a GEN goes onto whatever node is dyn_top when its
   generator is stepped. A node without a skip bit changes its phase
   only as dyn_top.

   So the frames are paired by depth, topmost first, and the first
   pair of one id and phase whose chains mirror each other below it
   holds the seam: at the pair, or at the top of the matching run of
   nodes above it, aligned on it. Below the pair only the skip-bit
   nodes and the parents of each GEN are compared. Two nodes reached
   by skip links stand at one place on their chains; the parents of a
   GEN need not, since each GEN went onto its own dyn_top. Either way,
   when a pair does not match, the seam is at or below each of its two
   nodes, and the pairing goes on from that pair; when the chains
   below a pair end at different places, it goes on from beneath the
   pair. The live nodes the search passes are the ones the transfer
   leaves, the template's the ones it copies, and below the seam it
   visits the skip-bit nodes alone.

   The template's frames above the seam's counterpart, or in the whole
   template when there is none, are reported in *out_frames. The GENs
   below the seam are reported in *out_gens, 0 when there is no seam:
   the restore records the run beneath each.
*/
void kos_chain_common_ancestor(
    KosContext *ctx,
    KosDynNode *tmpl,
    KosDynNode **out_live,
    KosDynNode **out_tmpl,
    unsigned *out_frames,
    unsigned *out_gens) {

  KosDynNode *live = KosContext_DYN_TOP(ctx);
  KosDynNode *live_frame;
  KosDynNode *tmpl_frame;
  KosDynNode *seam = NULL;
  KosDynNode *stop = NULL;
  size_t live_above;
  size_t tmpl_above;
  unsigned frames = 0;
  unsigned below = 0;
  unsigned gens = 0;

  live_frame = seam_frame_below(live, &live_above);
  tmpl_frame = seam_frame_below(tmpl, &tmpl_above);

  for (;;) {
    KosDynNode *resume_live;
    KosDynNode *resume_tmpl;

    /* the deeper frame steps down until the two are of one depth */
    while (live_frame && tmpl_frame
           && KosDynFrame_DEPTH(live_frame)
              != KosDynFrame_DEPTH(tmpl_frame)) {
      if (KosDynFrame_DEPTH(live_frame) > KosDynFrame_DEPTH(tmpl_frame)) {
        live = KosDynNode_PARENT(live_frame);
        live_frame = seam_frame_below(live, &live_above);
      } else {
        frames++;
        tmpl = KosDynNode_PARENT(tmpl_frame);
        tmpl_frame = seam_frame_below(tmpl, &tmpl_above);
      }
    }
    if (! live_frame || ! tmpl_frame)
      break;

    if (! seam_pair_matches(live_frame, tmpl_frame)) {
      resume_live = KosDynNode_PARENT(live_frame);
      resume_tmpl = KosDynNode_PARENT(tmpl_frame);
    } else if (seam_mirrors_below(
                   live_frame, tmpl_frame, &below, &resume_live,
                   &resume_tmpl)) {
      break;
    }

    /* the seam is at or below the pair to resume at, which is below
       this pair of frames: the pairing goes on from it, the template's
       frames above it counted */
    for (KosDynNode *node = tmpl_frame; node != resume_tmpl;
         node = KosDynNode_PARENT(node)) {
      if (KosDynNode_IS_FRAME(node))
        frames++;
    }
    live = resume_live;
    tmpl = resume_tmpl;
    live_frame = seam_frame_below(live, &live_above);
    tmpl_frame = seam_frame_below(tmpl, &tmpl_above);
  }

  /* No pair of frames holds the seam: the nodes below the lowest frame
     of each side are matched against each other, and every frame of
     the template is above whatever matches there. */
  if (! live_frame || ! tmpl_frame) {
    below = 0;
    while (tmpl_frame) {
      frames++;
      tmpl = KosDynNode_PARENT(tmpl_frame);
      tmpl_frame = seam_frame_below(tmpl, &tmpl_above);
    }
    while (live_frame) {
      live = KosDynNode_PARENT(live_frame);
      live_frame = seam_frame_below(live, &live_above);
    }
  }

  /* The nodes above the pair, aligned on it: a mismatch clears the
     node in hand, a match records one when none is in hand, so what
     remains is the top of the run that ends on the pair. With none,
     the seam is the pair itself. A template node in flight with none
     in hand is a mismatch: the frame above it did not pair. */
  for (; live_above > tmpl_above; live_above--)
    live = KosDynNode_PARENT(live);
  for (; tmpl_above > live_above; tmpl_above--)
    tmpl = KosDynNode_PARENT(tmpl);
  for (; live != live_frame;
       live = KosDynNode_PARENT(live), tmpl = KosDynNode_PARENT(tmpl)) {
    if (! seam_pair_matches(live, tmpl)
        || (! seam && kos_dyn_extent_in_flight(tmpl))) {
      seam = NULL;
      stop = NULL;
    } else if (! seam) {
      seam = live;
      stop = tmpl;
      gens = 0;
    } else if (KosDynNode_IS_GEN(live)) {
      gens++;
    }
  }
  if (! seam) {
    seam = live_frame;
    stop = tmpl_frame;
    gens = 0;
  }

  *out_live = seam;
  *out_tmpl = stop;
  *out_frames = frames;
  *out_gens = seam ? gens + below : 0;
}


// The end.
