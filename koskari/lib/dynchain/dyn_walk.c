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
  Included by dynchain.c. The chain walks: raise, return, loop and
  targeted unwinds, and the pop primitives they share.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === Dynamic chain walk and pop primitives === */

/**
   kos_dyn_gen_freeze, and with wound set kos_dyn_gen_freeze_wound: a
   constant at each, so the plain freeze tests nothing for the other.
*/
KOS_OP_INLINE int kos_dyn_gen_freeze_as(
    KosContext *ctx,
    KosDynGen *gen,
    const int wound) {

  KosGenState *state = KosDynGen_STATE(gen);
  KosDynNode *saved_parent;
  KosDynNode *ctx_active;
  KosDynNode *bottom;

  SAYF("[gen] freeze ENTER ctx=%p gen=%p dyn_top=%p (%s) gen_parent=%p\n",
       (void *) ctx, (void *) gen,
       (void *) KosContext_DYN_TOP(ctx),
       KosContext_DYN_TOP(ctx)
           ? kos_dynnode_kind_name(KosDynNode_KIND(KosContext_DYN_TOP(ctx)))
           : "NULL",
       (void *) KosDynNode_PARENT(gen));

#if VERBOSE_DEBUG
  if (KosContext_DYN_TOP(ctx)) {
    KosDynNode *n;
    SAY("[gen] freeze chain from dyn_top: ");
    for (n = KosContext_DYN_TOP(ctx); n; n = KosDynNode_PARENT(n))
      SAYF("%p %s -> ", (void *) n, kos_dynnode_kind_name(KosDynNode_KIND(n)));
    SAY("(end)");
  }
#endif

  ctx_active = KosContext_DYN_TOP(ctx);
  if (! ctx_active) {
    PyErr_SetString(PyExc_RuntimeError,
                    "kos_dyn_gen_freeze: no dyn_top");
    return -1;
  }

  /* The span's bottom node is the generator's root frame, whose parent
     is the GEN: gen came from kos_dyn_find_gen on the running frame,
     which sits on dyn_top's path. */
  bottom = state->bottom;
#if KOS_EVAL_SAFETYNET
  if (! bottom || KosDynNode_PARENT(bottom) != (KosDynNode *) gen) {
    PyErr_SetString(PyExc_SystemError,
                    "kos_dyn_gen_freeze: the span's bottom is not under gen");
    return -1;
  }
#endif

  /* 1. The span's live effects are listed by a walk over the skip
     links from dyn_top to the GEN, which changes nothing: a span with
     no skip-bit node is the one step to the GEN, taken here with no
     call. The list's sizing is the only refusal, taken while the
     chain is whole. A span with a winder is not frozen before each
     is left: they are listed with the effects, and the yield leaves
     them and comes back as the wound form, with the list standing and
     everything on it out. */
  if (wound) {
    /* nothing to list */
  } else if (likely(kos_dyn_skip_from(ctx_active) == (KosDynNode *) gen)) {
    state->effects.count = 0;
  } else {
    int winders = kos_dyn_effects_collect_winds(
        &state->effects, ctx_active, (KosDynNode *) gen);

    if (unlikely(winders != 0))
      return winders < 0 ? -2 : 1;
  }

  /* 2. The span leaves the chain: its bottom rests with no parent, and
     the live registers the next install of this head applies directly
     go with it. The state names the span only once dyn_top no longer
     does (step 5): the generator's traverse reports state->active and
     the context's reports dyn_top, and an effect going out below can
     allocate (the cell table's copy), so a collection in between would
     otherwise count the span's references twice. */
  saved_parent = KosDynNode_PARENT(gen);
  KosDynNode_PARENT(bottom) = NULL;
  kos_live_regs_capture(ctx, &state->frozen);

  /* An effect a node holds outside itself leaves with it, innermost
     first; the install puts the listed ones back. The span's interior
     unwind caches stay: they name nodes of this same span. */
  if (! wound && state->effects.count)
    kos_dyn_effects_out(ctx, &state->effects);

#if VERBOSE_DEBUG
  {
    KosDynNode *n;
    SAY("[gen] freeze storing in state->active: chain ");
    for (n = ctx_active; n; n = KosDynNode_PARENT(n))
      SAYF("%p %s -> ", (void *) n, kos_dynnode_kind_name(KosDynNode_KIND(n)));
    SAY("(end)");
  }
#endif

  /* 3. The GEN marked the span while it was installed; it rests in the
     state for the next install. */
  kos_dyngen_rest(gen);

  /* 4. Put the GEN's old parent onto ctx's active. The consumer below
     the GEN has not run since the install recorded its registers, so
     they are restored as recorded when the GEN still sat where it was
     installed; anything else rebuilds from the chain. */
  /* host.top always equals saved_parent here: both installs record the
     host and set the GEN's parent from the same dyn_top, and nothing
     re-parents a running GEN. The compare is kept for the same reason
     as the frozen.top compare in kos_dyn_gen_install. */
  if (saved_parent && saved_parent == state->host.top
      && state->host.frame) {
    kos_live_regs_apply(ctx, &state->host);
  } else {
    KosContext_DYN_TOP(ctx) = saved_parent;
    kos_dyn_resync_chain(ctx);
  }
  state->host.top = NULL;

  /* 5. The span is the state's now: dyn_top no longer names it. A
     span whose winders were left rests with no top recorded: the
     install's test of it fails, and finds the winders there. */
  state->active = ctx_active;
  if (wound)
    state->frozen.top = NULL;

  SAYF("[gen] freeze DONE ctx->dyn_top=%p (%s) frame_top=%p state=%p\n",
       (void *) KosContext_DYN_TOP(ctx),
       KosContext_DYN_TOP(ctx)
           ? kos_dynnode_kind_name(KosDynNode_KIND(KosContext_DYN_TOP(ctx)))
           : "NULL",
       (void *) KosContext_FRAME(ctx),
       (void *) state);
  return 0;
}


int kos_dyn_gen_freeze(KosContext *ctx, KosDynGen *gen) {
  return kos_dyn_gen_freeze_as(ctx, gen, 0);
}


int kos_dyn_gen_freeze_wound(KosContext *ctx, KosDynGen *gen) {
  return kos_dyn_gen_freeze_as(ctx, gen, 1);
}


/* === The walker === */


/**
   What a walk that takes nodes off the chain is: the event it carries
   and the caps a node needs to be offered that event before it
   leaves. One per caller, static const, so the walk inlines to a loop
   over constants.
*/
typedef struct KosTransit {
  uint8_t event;   /* KosXferEvent */
  uint16_t offer;  /* KOS_DYN_CAP_INTERCEPT, or 0 to offer nothing */
} KosTransit;


void kos_dyn_release_top(KosContext *ctx, KosDynNode *node) {

  if (KosDynNode_KIND(node) == KOS_DYN_FOREACH)
    kos_dyn_foreach_unwind(ctx, (KosDynForeach *) node);
  kos_dyn_commit_dyn_top(ctx, KosDynNode_PARENT(node));
  KosDynNode_PARENT(node) = NULL;
  kos_dynnode_free(node);
}


void kos_dyn_keep_top(KosContext *ctx, KosDynNode *node) {

  if (KosDynNode_KIND(node) == KOS_DYN_FOREACH)
    kos_dyn_foreach_keep(ctx, (KosDynForeach *) node);
  kos_dyn_commit_dyn_top(ctx, KosDynNode_PARENT(node));
  KosDynNode_PARENT(node) = NULL;
  kos_dyn_keep_node(node);
}


/**
   Walk from dyn_top down to stop, every node above stop leaving the
   chain. A node with no skip bit costs one test and its release. A
   node with one is offered the event when its caps meet t->offer,
   then unlinked under the event (kos_dyn_unlink_top), which runs,
   aborts or restores it as the event says.

   The walk ends with EVAL_NORMAL and *consumed 0 when dyn_top is stop
   or the chain is empty. It ends early with *at the node it stopped
   on: EVAL_NORMAL and *consumed 1 when that node consumed the offer,
   EVAL_RAISE when the offer failed, or the unlink's own answer when
   that was not NORMAL (a leave in flight, or a failure).
*/
static inline __attribute__((always_inline)) KosOpResult kos_dyn_walk(
    KosContext *ctx,
    const KosTransit *t,
    const KosDynNode *stop,
    KosDynNode **at,
    int *consumed) {

  *consumed = 0;

  for (;;) {
    KosDynNode *top = KosContext_DYN_TOP(ctx);
    KosOpResult r;

    if (! top || top == stop)
      return EVAL_NORMAL();

    KOS_TRACE_EVENTS_INC(KOS_TE_DYN_UNWIND_STEP);
    if (! (KosDynNode_CAPS(top) & KOS_DYN_CAP_SKIP)) {
      kos_dyn_release_top(ctx, top);
      continue;
    }

    if (KosDynNode_CAPS(top) & t->offer) {
      KosHandleResult hr = kos_dyn_handle(ctx, top, (KosXferEvent) t->event);

      if (hr != KOS_HANDLE_PASS) {
        *at = top;
        *consumed = (hr == KOS_HANDLE_CONSUMED);
        return *consumed ? EVAL_NORMAL() : EVAL_RAISE();
      }
    }

    r = kos_dyn_unlink_top(ctx, (KosXferEvent) t->event, 1);
    if (r.kind != KOS_RES_NORMAL) {
      *at = top;
      return r;
    }
  }
}


/**
   Generic unwind walk toward a target node. See dynchain.h for the
   contract. Pops until dyn_top == target or empty, crossing barriers.
   Callers: transform.c.
*/
KosOpResult kos_dyn_unwind_to_node(
    KosContext *ctx,
    const KosDynNode *target,
    KosXferEvent event,
    KosDynNode **out_pending) {

  /* nothing is offered: the event only tells each node why it leaves */
  const KosTransit transit = { (uint8_t) event, 0 };
  KosDynNode *at = NULL;
  int consumed;
  KosOpResult r;

  if (out_pending)
    *out_pending = NULL;
  if (KOS_XFER_TRACE)
    SAYF("[xfer] unwind_to_node: target=%p kind=%s",
         (void *) target, target ? kos_dynnode_kind_name(KosDynNode_KIND(target)) : "NULL");

  r = kos_dyn_walk(ctx, &transit, target, &at, &consumed);

  /* the node's leave is in flight: the caller stores what it carries
     on it, and that resumes once the node has left the chain */
  if (out_pending
      && (r.kind == KOS_RES_REPROLOGUE || r.kind == KOS_RES_AWAIT))
    *out_pending = at;
  if (KOS_XFER_TRACE && r.kind == KOS_RES_NORMAL)
    SAYF("[xfer] unwind_to_node: done, dyn_top=%p", (void *) KosContext_DYN_TOP(ctx));
  return r;
}


/**
   A FINALLY that consumed a control transfer takes it over: the operand
   stack is cleared and the transfer's value pushed for the handler,
   the pc moves to the handler, the node is disabled, and the pending
   kind is recorded so POP_FINALLY re-issues the transfer once the body
   is done. val is consumed. walk names the caller for the trace.
*/
static KosOpResult finally_take_control(
    KosContext *ctx,
    KosDynFinally *fin,
    PyObject *val,
    KosPendingReturnKind kind,
    const char *walk) {

  if (KosContext_StackClear(ctx) < 0) {
    Py_DECREF(val);
    return EVAL_RAISE();
  }
  if (KosContext_StackPushRef(ctx, val) < 0) {
    Py_DECREF(val);
    return EVAL_RAISE();
  }
  Py_DECREF(val);
  if (KosContext_FRAME(ctx))
    KosContext_SET_PC(ctx, KosDynFinally_HANDLER_PC(fin));
  KosDynFinally_ENABLED(fin) = 0;
  KosDynFinally_HANDLING_CONTROL(fin) = kind;
  if (KOS_XFER_TRACE)
    SAYF("[xfer] %s: delivered to FINALLY, pc=%u", walk,
         (unsigned) kos_insn_pc(KosDynFinally_HANDLER_PC(fin)));
  return EVAL_REPROLOGUE();
}


/**
   RETURN unwind walk to frame. See dynchain.h for the contract. Caller:
   eval.c eval_event_return.
*/
KosOpResult kos_dyn_unwind_return(
    KosContext *ctx,
    KosDynFrame *frame,
    PyObject *val,
    KosPendingReturnKind kind) {

  static const KosTransit transit = {
    KOS_XFER_EVENT_RETURN, KOS_DYN_CAP_INTERCEPT,
  };
  KosDynNode *at = NULL;
  int consumed;
  KosOpResult r;

  if (KOS_XFER_TRACE)
    SAYF("[xfer] unwind_return: target frame=%p", (void *) frame);

  r = kos_dyn_walk(ctx, &transit, (KosDynNode *) frame, &at, &consumed);

  if (consumed) {
    if (KosDynNode_IS_FINALLY(at))
      return finally_take_control(ctx, (KosDynFinally *) at, val,
                                  KOS_PENDING_RETURN_FRAME,
                                  "unwind_return");
    /* Other CONSUMED (e.g. GEN) not expected for RETURN walk */
    PyErr_SetString(PyExc_RuntimeError,
                    "handle(CONSUMED) during return walk: unexpected node");
    Py_DECREF(val);
    return EVAL_RAISE();
  }

  if (r.kind == KOS_RES_NORMAL) {
    if (KOS_XFER_TRACE)
      SAYF("[xfer] unwind_return: done, dyn_top=%p",
           (void *) KosContext_DYN_TOP(ctx));
    return r;
  }

  if (r.kind == KOS_RES_REPROLOGUE || r.kind == KOS_RES_AWAIT) {
    /* The node's leave started and will suspend; val is stored on the node
       and the return resumes once the node has left the chain. */
    if (kos_dyn_ob_store_return(at, val, (uint8_t) kind) < 0) {
      Py_XDECREF(r.val);
      return EVAL_RAISE();
    }
    return r;
  }
  Py_DECREF(val);
  return r;
}


/**
   Find the nearest enabled LOOP or FOREACH from dyn_top. A loop whose
   else clause is running has been disabled by CLEAR_LOOP or
   CLEAR_FOREACH and is finished: a break or continue issued there
   belongs to the loop enclosing it. A loop in another frame is not
   reachable: kos_dyn_unwind_to_loop refuses one below the current
   frame. Read-only; never sets PyErr. Callers: kos_dyn_unwind_to_loop
   serving BREAK/CONTINUE.
*/
KosDynNode *kos_dyn_find_loop(KosContext *ctx) {
  KosDynNode *node = KosContext_DYN_TOP(ctx);
  while (node) {
    if (kos_dyn_loop_is_enabled(node))
      return node;
    node = KosDynNode_PARENT(node);
  }
  return NULL;
}


/**
   BREAK/CONTINUE unwind walk to the innermost loop. See dynchain.h for the
   contract. Finds the loop region in the current frame, unwinds to it, then
   sets PC and stack per event. Callers: opcode/BREAK.c, opcode/CONTINUE.c.
*/
KosOpResult kos_dyn_unwind_to_loop(
    KosContext *ctx,
    KosXferEvent event,
    PyObject *result) {

  KosDynNode *region = kos_dyn_find_loop(ctx);
  if (! region) {
    Py_DECREF(result);
    PyErr_SetString(PyExc_RuntimeError,
                    (event == KOS_XFER_EVENT_BREAK)
                        ? "break outside loop"
                        : "continue outside loop");
    return EVAL_RAISE();
  }

  /* Same-frame check: loop must be in current frame (frame is ancestor) */
  {
    KosDynFrame *frame = KosContext_FRAME(ctx);
    int in_frame = 0;
    for (KosDynNode *n = region; n; n = KosDynNode_PARENT(n)) {
      if (n == (KosDynNode *) frame) {
        in_frame = 1;
        break;
      }
    }
    if (! frame || ! in_frame) {
      Py_DECREF(result);
      PyErr_SetString(PyExc_RuntimeError,
                      (event == KOS_XFER_EVENT_BREAK)
                          ? "break outside loop"
                          : "continue outside loop");
      return EVAL_RAISE();
    }
  }

  /* Walk from dyn_top toward the region, each node leaving under the
     event. The event is offered first, as the return walk offers
     RETURN: an enabled FINALLY consumes it and the value rides its
     stack through the finally body; POP_FINALLY re-issues the transfer
     once the region is gone. The loop lies under the current frame,
     so every node between is the frame's own. */
  {
    static const KosTransit on_break = {
      KOS_XFER_EVENT_BREAK, KOS_DYN_CAP_INTERCEPT,
    };
    static const KosTransit on_continue = {
      KOS_XFER_EVENT_CONTINUE, KOS_DYN_CAP_INTERCEPT,
    };
    uint8_t path = (event == KOS_XFER_EVENT_BREAK)
        ? KOS_PENDING_RETURN_BREAK : KOS_PENDING_RETURN_CONTINUE;
    KosDynNode *at = NULL;
    int consumed;
    KosOpResult r = (event == KOS_XFER_EVENT_BREAK)
        ? kos_dyn_walk(ctx, &on_break, region, &at, &consumed)
        : kos_dyn_walk(ctx, &on_continue, region, &at, &consumed);

    if (consumed) {
      if (KosDynNode_IS_FINALLY(at))
        return finally_take_control(
            ctx, (KosDynFinally *) at, result,
            (KosPendingReturnKind) path, "unwind_to_loop");
      PyErr_SetString(PyExc_RuntimeError,
                      "handle(CONSUMED) during loop walk: unexpected node");
      Py_DECREF(result);
      return EVAL_RAISE();
    }

    if (r.kind == KOS_RES_REPROLOGUE || r.kind == KOS_RES_AWAIT) {
      /* The node's leave started and will suspend: result is stored on
         the node with the event as its path, and the walk resumes
         from here once the node has left the chain, as a return does. */
      if (kos_dyn_ob_store_return(at, result, path) < 0) {
        Py_XDECREF(r.val);
        return EVAL_RAISE();
      }
      return r;
    }
    if (r.kind != KOS_RES_NORMAL) {
      Py_DECREF(result);
      return r;
    }
  }

  if (event == KOS_XFER_EVENT_CONTINUE) {
    /* Update region result with continue value */
    Py_XSETREF(KosDynRegion_RESULT(region), result);

    if (KosContext_StackClear(ctx) < 0)
      return EVAL_RAISE();

    KosContext_SET_PC(ctx, KosDynRegion_CONTINUE_PC(region));
    return EVAL_NORMAL();
  }

  /* KOS_XFER_EVENT_BREAK: read break_pc before popping, then pop, drop block,
     push result */
  KosOp *break_pc = KosDynRegion_BREAK_PC(region);

  /* A for-each that owns its iterator closes it as it is left: the
     break value waits on the node, the pc moves on, and the unlink
     runs the close and then delivers the value to the revealed block.
     A close still in flight leaves the node on the chain, and its
     settle does the rest. */
  if (KosDynNode_HAS_CAP(region, KOS_DYN_CAP_LEAVES)) {
    if (kos_dyn_ob_store_value(region, result) < 0)
      return EVAL_RAISE();
    KosContext_SET_PC(ctx, break_pc);
    return kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE, 0);
  }

  if (KosDynNode_IS_LOOP(region)) {
    if (kos_dyn_pop_loop(ctx, (KosDynLoop *) region) < 0) {
      Py_DECREF(result);
      return EVAL_RAISE();
    }
  } else if (kos_dyn_pop_foreach(ctx, (KosDynForeach *) region) < 0) {
    Py_DECREF(result);
    return EVAL_RAISE();
  }

  if (KosContext_StackPushRef(ctx, result) < 0) {
    Py_DECREF(result);
    return EVAL_RAISE();
  }
  Py_DECREF(result);

  KosContext_SET_PC(ctx, break_pc);
  return EVAL_NORMAL();
}



/**
   PEP 479 and PEP 525 at a generator's boundary: a StopIteration or
   StopAsyncIteration escaping the body is not the protocol's own end
   signal, so it becomes a RuntimeError with the original as its
   cause before any consumer -- the flattened consumer's step resume,
   the Python iterator adapter, the async-generator stepper -- can read it
   as exhaustion. Any other pending exception passes untouched.
*/
static void kos_dyn_gen_convert_escaping_stop(void) {
  if (PyErr_ExceptionMatches(PyExc_StopIteration))
    _PyErr_FormatFromCause(PyExc_RuntimeError,
                           "generator raised StopIteration");
  else if (PyErr_ExceptionMatches(PyExc_StopAsyncIteration))
    _PyErr_FormatFromCause(PyExc_RuntimeError,
                           "generator raised StopAsyncIteration");
}


/**
   RAISE unwind walk. See dynchain.h for the contract. Walks dyn_top down
   toward the innermost frame, offering handle(RAISE) then popping until a
   TRY or FINALLY consumes (jump to handler) or no handler remains, crossing
   frame and generator boundaries as the exception propagates. Returns
   KosOpResult (the eval-loop boundary type): EVAL_REPROLOGUE when a handler
   applied, EVAL_RESUME(NULL) when the live frame has a resume to take
   the failure, EVAL_RAISE when none remains, EVAL_AWAIT when an async
   unwind started. Callers: process_raise (the unified RAISE ingress in
   eval.c).
*/
KosOpResult kos_dyn_unwind_raise(KosContext *ctx) {
  #if VERBOSE_DEBUG
  if (! ctx) {
    SAY("[try_local] ctx=NULL\n");
  }
  else if (KosContext_FRAME(ctx)) {
    size_t _try_local_stack_len = 0;
    _try_local_stack_len = KosContext_StackLen(ctx);
    SAYF("[try_local] enter dyn_top=%p frame_top=%p acting_pc=%u stack_len=%zu\n",
         (void *) KosContext_DYN_TOP(ctx),
         (void *) KosContext_FRAME(ctx),
         (unsigned) kos_insn_pc(KosContext_ACTING_PC(ctx)),
         (size_t) _try_local_stack_len);
  }
  else {
    SAYF("[try_local] enter dyn_top=%p frame_top=NULL\n",
         (void *) KosContext_DYN_TOP(ctx));
  }

  #endif

  PyObject *saved_exc_typ = NULL;
  PyObject *saved_exc_val = NULL;
  PyObject *saved_exc_tb = NULL;

  while (KosContext_FRAME(ctx) && KosContext_DYN_TOP(ctx) != NULL) {

    /* The live frame's resume is first at every level, the frame the
       raise ingress entered with and every frame a pop or a generator
       teardown reveals: a resume is a halted instruction awaiting its
       delivery, and the failure is that delivery. The walk ends with
       RESUME and the resume takes the failure as a NULL, against a
       settled chain where it may thread on. A decline clears the
       resume and re-enters the walk from this same dyn_top, so this
       terminates. */
    if (KosDynFrame_RESUME_KIND(KosContext_FRAME(ctx)))
      return EVAL_RESUME(NULL);

    /* Frame crossing: cross into the caller section and keep walking.
       Handler discovery is node-authoritative - a live TRY/FINALLY node
       consumes via handle(); the extent table only supplies jump
       positions at node push time. The raise leaves the loop only at
       the chain root (NULL parent) or a generator node. */
    if (KosContext_DYN_TOP(ctx) == (KosDynNode *) KosContext_FRAME(ctx)) {
      if (! PyErr_Occurred())
        break;

      /* The head of the loop offered the failure to this frame's
         resume when it had one; a decline cleared it, so the frame is
         crossed like any other. */

      {
        KosDynNode *parent = KosDynNode_PARENT(KosContext_DYN_TOP(ctx));
        if (! parent)
          break;
        if (KosDynNode_IS_GEN(parent)) {
          kos_dyn_gen_convert_escaping_stop();
          if (! KosDynNode_PARENT(parent))
            /* Adapter-driven generator: the GEN is the context root and
               the raise exits to the Python driver, which translates it
               (anext / demand step). */
            break;

          /* Flattened generator: the raise propagates INTO the consumer
             at the iteration point, per Python generator semantics. The
             generator is finished by the exception: add its frame to
             the traceback, unlink frame+GEN (the chain state here -- frame
             on top, GEN parent, consumer below -- is exactly the
             exhaustion shape, and the teardown frees both), then mark
             the owner closed, and continue the walk so the consumer's
             regions can catch. */
          kos_eval_note_crossed_frame(ctx);
          {
            PyObject *owner = Py_NewRef(KosDynGen_OWNER(parent));
            KosIterSlots *islots;
            PyObject *typ = NULL, *val = NULL, *tb = NULL;

            PyErr_Fetch(&typ, &val, &tb);
            if (kos_dyn_teardown_gen_exhausted(ctx) < 0) {
              Py_XDECREF(typ);
              Py_XDECREF(val);
              Py_XDECREF(tb);
              Py_DECREF(owner);
              return EVAL_FATAL();
            }
            PyErr_Restore(typ, val, tb);
            if (KosIter_CheckSlots(owner, &islots))
              islots->ki_finish(owner, 1);
            Py_DECREF(owner);
          }
          continue;
        }
        /* Add the frame to the exception's traceback before it goes. */
        kos_eval_note_crossed_frame(ctx);
        if (kos_dyn_pop_frame(ctx) < 0)
          return EVAL_FATAL();
      }
      continue;
    }

    KosDynNode *top = KosContext_DYN_TOP(ctx);

    KOS_TRACE_EVENTS_INC(KOS_TE_RAISE_LOCAL_WALK_ITER);

    SAYF("[try_local] walk top=%p kind=%s\n",
         (void *) top,
         kos_dynnode_kind_name(KosDynNode_KIND(top)));

    /* A node with no skip bit intercepts nothing, runs nothing and
       holds nothing a raise must give back: its leaving is its
       release, as in kos_dyn_walk. */
    if (! (KosDynNode_CAPS(top) & KOS_DYN_CAP_SKIP)) {
      kos_dyn_release_top(ctx, top);
      continue;
    }

    /* Cap fast check: nodes that intercept RAISE are dispatched to the
       handle phase; everything else goes straight to unwind/pop. */
    if (KosDynNode_HAS_CAP(top, KOS_DYN_CAP_INTERCEPT)) {

    /* Handle phase: offer RAISE to node before unwind.  If consumed,
       deliver to handler and return.  Otherwise pop and continue. */
    {
      KosHandleResult hr = kos_dyn_handle(ctx, top, KOS_XFER_EVENT_RAISE);
      SAYF("[try_local] kos_dyn_handle RAISE hr=%d (%s)\n",
           (int) hr,
           hr == KOS_HANDLE_CONSUMED ? "CONSUMED"
             : hr == KOS_HANDLE_PASS ? "PASS"
             : hr == KOS_HANDLE_ERROR ? "ERROR" : "?");

      if (hr == KOS_HANDLE_CONSUMED) {
        if (KosDynNode_IS_GEN(top)) {
          kos_dyn_gen_convert_escaping_stop();
          if (! KosDynNode_PARENT(top)) {
            /* Adapter-driven generator: the GEN is the context root and
               the raise exits to the Python driver, which translates it. */
            kos_eval_prepare_boundary_raise(ctx);
            return EVAL_RAISE();
          }

          /* Flattened generator whose frame the earlier raise phases
             already crossed (dyn_top is the GEN itself). Its unlink
             finishes it, with the raise held across the free; the walk
             continues so the raise propagates into the consumer's
             regions, per Python generator semantics. Unlinking a GEN
             that has a parent cannot fail. */
          if (kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_RAISE, 1).kind
              != KOS_RES_NORMAL)
            return EVAL_FATAL();
          continue;
        }

        KosDynNode *region = top;
        KosOp *handler_pc =
            kos_dynnode_raise_handler_pc_for_try_finally(ctx, region);

        if (KosDynNode_IS_TRY(region) || KosDynNode_IS_FINALLY(region)) {
          if (KosContext_StackClear(ctx) < 0) {
            return EVAL_FATAL();
          }
        }

        SAYF("[try_local] CONSUMED region=%s handler_pc=%u\n",
             KosDynNode_IS_TRY(region) ? "TRY" : "FINALLY",
             (unsigned) kos_insn_pc(handler_pc));
        KosContext_SET_PC(ctx, handler_pc);

        if (KosDynNode_IS_TRY(region))
          KosDynTry_ENABLED((KosDynTry *) region) = 0;
        else
          KosDynFinally_ENABLED((KosDynFinally *) region) = 0;

        {
          /* The region now owns the handled exception. Save what the
             thread state showed, to give back when the region leaves,
             then make the raise handler-visible. A FINALLY also keeps
             its own reference for the re-raise at POP_FINALLY, which a
             region nested in the finally body must not disturb. */
          KosExcState raised;
          KosExc_Init(&raised);
          /* The handler reads e.__traceback__, which holds an entry
             for every Koskari frame the raise crossed; add this frame
             at the raising pc, as the boundary does when an exception
             leaves to Python. */
          kos_eval_note_crossed_frame(ctx);
          KosExc_TakeRaised(&raised);
          kos_exc_slot_displace(kos_dyn_region_slot(region));
          if (KosDynNode_IS_FINALLY(region)) {
            KosExc_Clear(KosDynFinally_HANDLING((KosDynFinally *) region));
            KosExc_Copy(KosDynFinally_HANDLING((KosDynFinally *) region),
                        &raised);
          }
          KosExc_Install(&raised);
        }

        if (KosDynNode_IS_FINALLY(region))
          KosDynFinally_HANDLING_RAISE((KosDynFinally *) region) = 1;
        return EVAL_REPROLOGUE();
      }

      if (hr == KOS_HANDLE_ERROR) {
        return EVAL_FATAL();
      }
    }

    }  /* KOS_DYN_CAP_INTERCEPT */

    /* PASS: unwind and pop */
    {
      /* Everything the code after the pop needs from the node is read
         here: a pop that completes unlinks and frees it. */
      int top_may_swallow = (top && KosDynNode_HAS_CAP(top, KOS_DYN_CAP_CATCH));
      KosOp *catch_resume_pc = kos_dynnode_catch_resume_pc(top);
      int top_is_wind = (top && KosDynNode_IS_WIND(top));
      int top_is_barrier =
          (top && KosDynNode_HAS_CAP(top, KOS_DYN_CAP_BARRIER));
      /* A goal waits on this node for a thunk that sat above it: the
         walk crossed that thunk, so once the node is unlinked the goal
         is told. Its id is read now, as the unlink frees the node. */
      uint32_t waited_id = (KosDynNode_FLAGS(top) & KOS_DYNF_GOAL_WAIT)
          ? kos_dynnode_id(top) : 0;
      /* A wind about to fire its after-thunk runs it clean: the
         exception in flight is held here and stored on the node once
         the thunk has started. A wind (or with) whose thunk is dead is
         aborted by the unlink and never fires, so the exception stays
         pending for the unlink to chain what the node was holding. A
         with fires __exit__ with the exception as its argument and
         stores it itself. */
      int needs_preserve =
          (top_is_wind && ! kos_dyn_extent_in_flight(top));
      if (needs_preserve && PyErr_Occurred())
        PyErr_Fetch(&saved_exc_typ, &saved_exc_val, &saved_exc_tb);

      /* A barrier is crossed here in one unlink: a raise walks through
         a prompt, which runs no leave and holds no obligation. */
      KosOpResult pop_res =
          kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_RAISE, top_is_barrier);
      if (saved_exc_typ != NULL) {
        if (top_is_wind
            && (pop_res.kind == KOS_RES_REPROLOGUE
                || pop_res.kind == KOS_RES_AWAIT)) {
          /* After-thunk started: store the exception on the wind so the
             thunk runs with no pending error; the unlink re-raises it
             once the thunk completes. */
          if (kos_dyn_ob_store_exception(top, saved_exc_typ, saved_exc_val,
                                        saved_exc_tb) < 0) {
            Py_XDECREF(pop_res.val);
            return EVAL_FATAL();
          }
        } else if (PyErr_Occurred()) {
          /* The pop ran user teardown and it raised; the new exception
             supersedes the one in flight, which chains in as __context__
             (never clobbered). */
          PyObject *ntyp = NULL, *nval = NULL, *ntb = NULL;
          PyErr_Fetch(&ntyp, &nval, &ntb);
          kos_exc_supersede_chain(&ntyp, &nval, &ntb,
                                  saved_exc_typ, saved_exc_val,
                                  saved_exc_tb);
          PyErr_Restore(ntyp, nval, ntb);
        } else {
          PyErr_Restore(saved_exc_typ, saved_exc_val, saved_exc_tb);
        }
        saved_exc_typ = saved_exc_val = saved_exc_tb = NULL;
      }
      /* unlinked: dyn_top moved off the node, and no leave of its own
         started a call above it */
      if (waited_id && KosContext_DYN_TOP(ctx) != top
          && pop_res.kind != KOS_RES_REPROLOGUE
          && pop_res.kind != KOS_RES_AWAIT)
        kos_xfer_goal_thunk_died(ctx, top, waited_id);
      if (pop_res.kind == KOS_RES_AWAIT) {
        return pop_res;
      }
      if (pop_res.kind == KOS_RES_REPROLOGUE) {
        return EVAL_REPROLOGUE();
      }
      if (pop_res.kind != KOS_RES_NORMAL) {
        if (pop_res.kind == KOS_RES_FATAL) {
          /* Evaluator-internal fault: allowed to abend the loop. */
          return EVAL_FATAL();
        }
        /* A leave raised: the superseding exception keeps walking. The
           failing node is still in place, its call dead at dyn_top, so
           the unlink aborts it without re-running anything and chains
           what it was holding under the new exception. */
        if (KosContext_DYN_TOP(ctx) == top) {
          KosOpResult again = kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_RAISE, 1);
          if (again.kind != KOS_RES_NORMAL && again.kind != KOS_RES_RAISE) {
            Py_XDECREF(again.val);
            return EVAL_FATAL();
          }
          if (KosContext_DYN_TOP(ctx) == top) {
            /* the node refused to leave twice: no progress possible */
            PyErr_SetString(PyExc_SystemError,
                            "raise walk: a node's leave keeps failing");
            return EVAL_FATAL();
          }
          if (waited_id)
            kos_xfer_goal_thunk_died(ctx, top, waited_id);
        }
        continue;
      }
      if (top_may_swallow && ! PyErr_Occurred()) {
        if (catch_resume_pc && KosContext_FRAME(ctx)) {
          KosContext_SET_PC(ctx, catch_resume_pc);
        }
        return EVAL_REPROLOGUE();
      }
    }
  }

  /* No handler found */
  {
    SAY("[try_local] no handler found -> RAISE\n");
    kos_eval_prepare_boundary_raise(ctx);
    return EVAL_RAISE();
  }
}


// The end.
