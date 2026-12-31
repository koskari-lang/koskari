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
  Included by dynchain.c. The KOS_DYN_FRAME node: function activation
  records, their push, pop, tail reset and caching.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynFrame implementation === */


int kos_code_fits_namespace(KosCode *code, PyObject *ns) {

  if (! KosCode_USES_FAST(code))
    return 0;

  if (! ns || ! KosNamespace_SupportsFast(ns)) {
    PyErr_Format(PyExc_RuntimeError,
                 "code %R uses fast slots but namespace %R does not"
                 " support them", KosCode_NAME(code), ns ? ns : Py_None);
    return -1;
  }

  if (KosNamespace_FAST_COUNT(ns) < KosCode_FAST_NEED(code)) {
    PyErr_Format(PyExc_RuntimeError,
                 "code %R needs %u fast slots; namespace %R has %zu",
                 KosCode_NAME(code), (unsigned) KosCode_FAST_NEED(code),
                 ns, (size_t) KosNamespace_FAST_COUNT(ns));
    return -1;
  }

  return 0;
}


/**
  Allocate a FRAME node: code and namespace attached, operand segment
  aimed at the embedded inline storage. Frame takes a strong reference
  to code.
   Callers: internal frame construction, kos_dyn_push_frame.
*/
KosDynFrame *kos_dynframe_new(
    KosDynNode *parent,
    KosCode *code,
    PyObject *ns) {

  KosDynFrame *frame = kos_dynnode_alloc(KOS_DYN_FRAME);
  if (! frame) {
    Py_XDECREF(ns);
    return NULL;
  }

  /* A frame with code introduces its namespace; a native or
     placeholder frame carries the live namespace as an owned fill, as
     any non-introducer node does, and must not report it as its own. */
  kos_dynnode_init(frame, KOS_DYN_FRAME, parent,
                   code ? KOS_DYN_CAP_OWNS_NS : 0);
  if (code) {
    if (kos_code_fits_namespace(code, ns) < 0) {
      Py_XDECREF(ns);
      kos_dynnode_return_to_freelist(frame);
      return NULL;
    }
    Py_INCREF(code);
  }
  KosDynFrame_CODE(frame) = code;  /* owned */
  KosDynFrame_PC(frame) = kos_code_entry(code);
  KosDynFrame_ACTING_PC(frame) = KosDynFrame_PC(frame);
  kos_dynnode_use_inline_segment((KosDynNode *) frame);
  KosDynFrame_NS(frame) = ns;  /* ownership transferred (already stole ref) */
  KosDynFrame_FLAGS(frame) = 0;
  kos_dynframe_note_parent(frame);
  KosDynFrame_DEPTH(frame) = 1;  /* a root until an install says otherwise */
  KosDynFrame_CACHE_SLOT(frame) = NULL;
  KosDynFrame_RESUME_KIND(frame) = NULL;
  KosDynFrame_RESUME_STATE(frame) = NULL;
  KosDynFrame_FN(frame) = NULL;
  KosDynFrame_BACK_FRAME(frame) = NULL;
  return frame;
}


/**
   What a frame kept for a continuation gives up as it leaves the
   chain: a holder's cache slot it was to return to, which may be gone
   by the time the template is freed, and the links to the frame and
   segment below it. Its namespace is revealed, since the continuation
   can be stored back into scope, and the function's frame cache takes
   no frame with a revealed namespace, so the frame gives up its
   function reference too, as a copy does. A step it was waiting on is
   abandoned. A resume whose kind has a capture is captured in place:
   the frame holds the capture under the capture kind, and the live
   state is released as it is for any frame that gets no delivery.
   Callers: kos_dyn_keep_node.

   :return: 0, or -1 with the error set when the capture could not be
       made: the frame is kept with no resume
*/
static int kos_dynframe_keep(KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);

  KosNamespace_TrackChain(KosDynFrame_NS(frame));

  /* only prevents the frame cache offer kos_dynframe_free would make:
     the namespace was just revealed, so the cache would refuse it */
  Py_CLEAR(KosDynFrame_FN(frame));

  KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_RETURN_TO_CACHE;
  KosDynFrame_CACHE_SLOT(frame) = NULL;
  KosDynFrame_BACK_FRAME(frame) = NULL;
  if (KosDynNode_STACK((KosDynNode *) frame))
    KosSegment_BACK(KosDynNode_STACK((KosDynNode *) frame)) = NULL;

  /* the step the frame waited on ends with its leaving, as a kept
     FOREACH's has; the state stays, for the copies to resume */
  if (kind && kind->steps) {
    if (kos_dynframe_take_step(frame) && kind->abandon)
      kind->abandon(KosDynFrame_RESUME_STATE(frame));
    KosDynFrame_FLAGS(frame) |= KOS_FRAME_STEP_COPIED;
  }

  if (kind && kind->capture) {
    void *state = KosDynFrame_RESUME_STATE(frame);
    PyObject *capture = kind->capture(kind, state);

    if (! capture) {
      kos_dynframe_clear_resume(frame);
      return -1;
    }
    KosDynFrame_RESUME_KIND(frame) = &kos_capture_resume_kind;
    KosDynFrame_RESUME_STATE(frame) = capture;
    if (kind->clear)
      kind->clear(state);
  }
  return 0;
}


/**
   The copy of a frame with its operand segment, without the frame's
   resume: its code, pc and acting pc, its namespace revealed, its
   flags less a cache return and a copied step, and its depth. The
   copy takes no cache slot, function or back frame, and holds no
   resume until kos_dynframe_capture or kos_dynframe_apply gives it
   one.

   :return: the copy, or NULL with the error set
*/
static KosDynFrame *kos_dynframe_copy(KosDynFrame *frame) {

  KosDynFrame *copy = kos_dynnode_clone_base(frame);

  if (! copy)
    return NULL;

  if (kos_dyn_clone_copy_segment((KosDynNode *) copy,
                                 (KosDynNode *) frame) < 0) {
    kos_dynnode_return_to_freelist(copy);
    return NULL;
  }

  KosDynFrame_CODE(copy) = KosDynFrame_CODE(frame);  /* owned */
  Py_XINCREF(KosDynFrame_CODE(copy));
  KosDynFrame_PC(copy) = KosDynFrame_PC(frame);
  KosDynFrame_ACTING_PC(copy) = KosDynFrame_ACTING_PC(frame);

  /* a continuation can be stored back into scope; reveal the frame's
     namespace chain to the cyclic collector */
  KosDynFrame_NS(copy) = KosNamespace_Reveal(KosDynFrame_NS(frame));

  KosDynFrame_FLAGS(copy) = KosDynFrame_FLAGS(frame)
      & ~(KOS_FRAME_RETURN_TO_CACHE | KOS_FRAME_STEP_COPIED);
  /* A copy stands where its source stood; kos_dyn_apply_segment
     renumbers a copy made for an attach. */
  KosDynFrame_DEPTH(copy) = KosDynFrame_DEPTH(frame);
  KosDynFrame_CACHE_SLOT(copy) = NULL;
  /* copies opt out of the per-function frame cache */
  KosDynFrame_FN(copy) = NULL;
  /* borrowed unwind cache is meaningless off the source's chain */
  KosDynFrame_BACK_FRAME(copy) = NULL;
  KosDynFrame_RESUME_KIND(copy) = NULL;
  KosDynFrame_RESUME_STATE(copy) = NULL;
  return copy;
}


/**
   The copy of a live frame that a continuation's template holds: the
   frame with its operand segment (kos_dynframe_copy) and its resume.
   A resume whose kind has a capture is copied by it, and the copy
   holds the capture under the capture kind, which makes its enter
   one with something to do (kos_dynframe_has_enter); any other
   resume is
   copied by its kind's clone, and one that steps leaves the copy with
   no step open (KOS_FRAME_STEP_COPIED). No resume is refused: a kind
   whose state no continuation can hold answers a dud for its capture
   (kos_resume_dud_capture), and the refusal is the dud's apply. A
   kind with neither a capture nor a clone is an error in every build
   (SystemError), never called through. Callers: kos_dyn_capture.

   :return: the copy, or NULL with the error set
*/
static KosDynFrame *kos_dynframe_capture(KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);
  KosDynFrame *copy;

  if (unlikely(kind && ! kind->capture && ! kind->clone)) {
    PyErr_Format(PyExc_SystemError,
                 "kos_dynframe_capture: a resume '%s' with neither a"
                 " capture nor a clone",
                 kind->name ? kind->name : "?");
    return NULL;
  }

  copy = kos_dynframe_copy(frame);
  if (! copy || ! kind)
    return copy;

  if (kind->capture) {
    PyObject *capture = kind->capture(kind, KosDynFrame_RESUME_STATE(frame));

    if (! capture) {
      kos_dynnode_free((KosDynNode *) copy);
      return NULL;
    }
    KosDynFrame_RESUME_KIND(copy) = &kos_capture_resume_kind;
    KosDynFrame_RESUME_STATE(copy) = capture;
    return copy;
  }

  KosDynFrame_RESUME_STATE(copy) =
      kind->clone(KosDynFrame_RESUME_STATE(frame));
  KosDynFrame_RESUME_KIND(copy) = kind;
  if (kind->steps)
    KosDynFrame_FLAGS(copy) |= KOS_FRAME_STEP_COPIED;
  return copy;
}


/**
   The copy of a template's frame that an application attaches: the
   frame with its operand segment (kos_dynframe_copy) and the frame's
   resume as it stands, copied by its kind's clone. A capture, held
   under the capture kind, is shared. A resume that steps leaves the
   copy with no step open (KOS_FRAME_STEP_COPIED). A resume of a kind
   with a capture is held in a template as that capture, so a
   template's resume that cannot be cloned is an error in every build
   (SystemError), never called through. Callers: kos_dyn_apply.

   :return: the copy, or NULL with the error set
*/
static KosDynFrame *kos_dynframe_apply(KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);
  KosDynFrame *copy;

  if (unlikely(kind && ! kind->clone)) {
    PyErr_Format(PyExc_SystemError,
                 "kos_dynframe_apply: a resume '%s' that cannot be cloned",
                 kind->name ? kind->name : "?");
    return NULL;
  }

  copy = kos_dynframe_copy(frame);
  if (! copy || ! kind)
    return copy;

  KosDynFrame_RESUME_STATE(copy) =
      kind->clone(KosDynFrame_RESUME_STATE(frame));
  KosDynFrame_RESUME_KIND(copy) = kind;
  if (kind->steps)
    KosDynFrame_FLAGS(copy) |= KOS_FRAME_STEP_COPIED;
  return copy;
}


/**
   A provider's own node, a GEN or a frame whose capture was applied,
   opened a step of its provider as it went onto the chain: the step
   is the one the resume of the frame beneath node is for, and that
   frame finishes it when it takes the outcome.
*/
static void kos_dynframe_holds_step_beneath(KosDynNode *node) {

  KosDynNode *below = KosDynNode_PARENT(node);

  while (below && ! KosDynNode_IS_FRAME(below))
    below = KosDynNode_PARENT(below);
  if (below)
    KosDynFrame_FLAGS(below) &= ~KOS_FRAME_STEP_COPIED;
}


/**
   The region that holds the iterator frame's resume steps is leaving
   the chain, or stays on it through an application that replaces the
   resume: the step ends with no delivery. A step kind with no abandon
   is a region's (KosResumeKind.abandon). The resume stays on the
   frame, marked as a copied one, so nothing after this tells the
   iterator again. Nothing changes when the frame's resume is of any
   other kind. Callers: kos_dynforeach_leave, kos_dynforeach_restore.

   :return: 1 when the step was the frame's own, whose iterator the
       region is to tell; 0 otherwise
*/
static int kos_dynframe_end_region_step(KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);
  int own;

  if (! kind || ! kind->steps || kind->abandon)
    return 0;

  own = kos_dynframe_take_step(frame);
  KosDynFrame_FLAGS(frame) |= KOS_FRAME_STEP_COPIED;
  return own;
}


/**
   The frames from top down to the root give up the steps their
   resumes hold, with no provider told: each is marked as holding a
   copied resume, so its free abandons nothing. For a span given up
   for a copy of it, whose providers the copy may share. Callers:
   kos_dyngen_enter.
*/
static void kos_dynframe_give_up_steps(KosDynNode *top) {

  for (KosDynNode *n = top; n; n = KosDynNode_PARENT(n)) {
    const KosResumeKind *kind;

    if (! KosDynNode_IS_FRAME(n))
      continue;
    kind = KosDynFrame_RESUME_KIND(n);
    if (kind && kind->steps)
      KosDynFrame_FLAGS(n) |= KOS_FRAME_STEP_COPIED;
  }
}


/**
   Whether a frame's enter has anything to do: it holds its resume as
   a capture, which the enter applies. Callers:
   kos_dyn_node_has_enter.
*/
static int kos_dynframe_has_enter(KosDynFrame *frame) {
  return KosDynFrame_RESUME_KIND(frame) == &kos_capture_resume_kind;
}


/**
   What a frame of a continuation's copy does once its piece is
   linked: a resume held as a capture, under the capture kind, takes
   its live state from the apply of the kind the capture's header
   names, which opens the step the resume of the frame beneath is
   for. Callers: kos_dyn_enter.

   :return: 0, or -1 with the kind's refusal set and the frame holding
       its capture still
*/
static int kos_dynframe_enter(KosContext *ctx, KosDynFrame *frame) {

  const KosResumeKind *kind;
  PyObject *capture;
  void *state;

  if (KosDynFrame_RESUME_KIND(frame) != &kos_capture_resume_kind)
    return 0;

  capture = (PyObject *) KosDynFrame_RESUME_STATE(frame);
  kind = KosResumeCapture_KIND(capture);
  state = kind->apply(ctx, capture);
  if (! state)
    return -1;

  KosDynFrame_RESUME_KIND(frame) = kind;
  KosDynFrame_RESUME_STATE(frame) = state;
  Py_DECREF(capture);
  kos_dynframe_holds_step_beneath((KosDynNode *) frame);
  return 0;
}


/**
   A frame of the seam's run takes back what copy, its template's
   apply, holds: its own demand mark, which a demand call it made in
   tail position since may have set; its pc and acting pc; and its
   resume. The resume the live frame held gets no delivery: it is
   cleared first, which gives up a step it had open. A resume the copy
   holds as a capture, under the capture kind, takes its live state
   from the apply of the kind the capture's header names, which opens
   its step. A resume that steps is a copied one on the live frame
   (KOS_FRAME_STEP_COPIED). The live registers are the authority for
   the current frame and are flushed back into it whenever the frame
   changes, so its pcs go into them too. Callers: kos_dyn_restore.

   :return: 0, or -1 with the kind's refusal set, the frame holding no
       resume and its pcs as they were
*/
static int kos_dynframe_restore(
    KosContext *ctx,
    KosDynFrame *live,
    KosDynFrame *copy) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(copy);
  void *state = KosDynFrame_RESUME_STATE(copy);

  KosDynFrame_FLAGS(live) = (KosDynFrame_FLAGS(live) & ~KOS_FRAME_DEMAND)
      | (KosDynFrame_FLAGS(copy) & KOS_FRAME_DEMAND);
  kos_dynframe_clear_resume(live);

  if (kind == &kos_capture_resume_kind) {
    PyObject *capture = (PyObject *) state;

    kind = KosResumeCapture_KIND(capture);
    state = kind->apply(ctx, capture);
    if (! state)
      return -1;
    Py_DECREF(capture);
  }

  /* the copy's resume is handed over, so the copy no longer owns it */
  KosDynFrame_RESUME_KIND(copy) = NULL;
  KosDynFrame_RESUME_STATE(copy) = NULL;
  KosDynFrame_RESUME_KIND(live) = kind;
  KosDynFrame_RESUME_STATE(live) = state;
  if (kind && kind->steps)
    KosDynFrame_FLAGS(live) |= KOS_FRAME_STEP_COPIED;

  KosDynFrame_PC(live) = KosDynFrame_PC(copy);
  KosDynFrame_ACTING_PC(live) = KosDynFrame_ACTING_PC(copy);
  if (live == KosContext_FRAME(ctx)) {
    KosContext_SET_PC(ctx, KosDynFrame_PC(copy));
    ctx->acting_pc = KosDynFrame_ACTING_PC(copy);
  }
  return 0;
}


void *kos_resume_clone_shared(void *state) {
  return state;
}


/**
   The clone of a state that is one owned Python object: a new
   reference to the same object.
*/
void *kos_resume_clone_object(void *state) {
  Py_XINCREF((PyObject *) state);
  return state;
}


/* === The capture kind === */


/**
   The capture kind's resume: a frame holding a capture is applied
   before anything runs on it. A delivery to one releases the value
   and the capture and raises SystemError.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult capture_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) ctx;
  Py_XDECREF(value);
  Py_DECREF((PyObject *) state);
  PyErr_SetString(PyExc_SystemError,
                  "a delivery to a frame holding a capture");
  return EVAL_RAISE();
}


/* The capture kind's clear: the capture is released. */
static void capture_clear(void *state) {
  Py_DECREF((PyObject *) state);
}


/* The capture kind's traverse: the capture is the state's one object. */
static int capture_traverse(void *state, visitproc visit, void *arg) {
  Py_VISIT((PyObject *) state);
  return 0;
}


const KosResumeKind kos_capture_resume_kind = {
  "capture", capture_resume, capture_clear, kos_resume_clone_object,
  NULL, 0, capture_traverse, NULL, 0, NULL, NULL };


/* === The dud kind === */


/**
   What a continuation holds of a resume whose state it cannot hold:
   the kind the resume was of, by whose name the apply refuses.
*/
typedef struct KosResumeDud {
  KosResumeCapture head;  /* kos_dud_resume_kind, whose apply raises */
  const KosResumeKind *stands_for;
} KosResumeDud;


/* Readied in koskari_dynchain_init and bound to no name: a
   continuation's template is the one holder of an instance. */
static PyTypeObject KosResumeDudType = {
  PyVarObject_HEAD_INIT(NULL, 0)

  .tp_name = "koskari.lib.ResumeDud",
  .tp_basicsize = sizeof(KosResumeDud),
  .tp_itemsize = 0,
  .tp_flags = Py_TPFLAGS_DEFAULT,
  .tp_doc = "what a continuation holds of a resume it cannot apply",
};


PyObject *kos_resume_dud_capture(const KosResumeKind *kind, void *state) {

  KosResumeDud *dud = PyObject_New(KosResumeDud, &KosResumeDudType);

  (void) state;
  if (! dud)
    return NULL;

  dud->head.kind = &kos_dud_resume_kind;
  dud->stands_for = kind;
  return (PyObject *) dud;
}


/* The dud kind's apply: the refusal, by the name of the kind the dud
   stands for. No live state is ever made. */
static void *dud_apply(KosContext *ctx, PyObject *capture) {

  const KosResumeKind *kind = ((KosResumeDud *) capture)->stands_for;

  (void) ctx;
  PyErr_Format(PyExc_RuntimeError,
               "cannot apply a continuation across native frame '%s'",
               kind->name ? kind->name : "?");
  return NULL;
}


/**
   The dud kind's resume. No frame holds a state under the dud kind,
   since its apply makes none, so nothing is delivered here; a
   delivery releases the value and raises SystemError.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult dud_resume(
    KosContext *ctx,
    void *state,
    PyObject *value) {

  (void) ctx;
  (void) state;
  Py_XDECREF(value);
  PyErr_SetString(PyExc_SystemError, "a delivery to a dud resume");
  return EVAL_RAISE();
}


const KosResumeKind kos_dud_resume_kind = {
  "dud", dud_resume, NULL, NULL, NULL, 0, NULL, NULL, 0, NULL,
  dud_apply };


void kos_dynframe_clear_resume(KosDynFrame *frame) {

  const KosResumeKind *kind = KosDynFrame_RESUME_KIND(frame);
  void *state = KosDynFrame_RESUME_STATE(frame);

  /* The clear can run code (a delegate's close, a release) that
     reaches this frame, a collection's traverse included; the frame
     no longer names the state it is releasing. */
  KosDynFrame_RESUME_KIND(frame) = NULL;
  KosDynFrame_RESUME_STATE(frame) = NULL;
  if (! kind)
    return;
  if (kos_dynframe_take_step(frame) && kind->abandon)
    kind->abandon(state);
  if (kind->clear)
    kind->clear(state);
}


/**
   Release stack chain and namespace; return node to freelist. Callers:
   kos_dynnode_free, chain teardown.

   When the frame carries a cache-participation fn reference, offer the
   node to the function's frame cache first; cached or not, the fn
   reference is released here, so a cached node sits fn-less and the
   fn -> frame -> fn cycle can never form.
*/
void kos_dynframe_free(KosDynFrame *frame) {
  if (! frame)
    return;

  kos_dynframe_clear_resume(frame);

  /* A frame set by KosNativeFrame_CacheOnFree, completing or declining
     a failure: cache_slot is the holder's cache slot; offer the frame
     there before the ordinary teardown. */
  if (KosDynFrame_FLAGS(frame) & KOS_FRAME_RETURN_TO_CACHE) {
    KosDynFrame **cache =
        (KosDynFrame **) KosDynFrame_CACHE_SLOT(frame);
    KosDynFrame_FLAGS(frame) &= ~KOS_FRAME_RETURN_TO_CACHE;
    KosDynFrame_CACHE_SLOT(frame) = NULL;
    if (cache && kos_dynframe_cache_inert(frame, cache))
      return;
  }

  {
    PyObject *fn = KosDynFrame_FN(frame);
    if (fn) {
#if KOS_TRACE_EVENTS
      /* read before the offer: caching resets the frame flags */
      int coro_root = (KosDynFrame_FLAGS(frame) & KOS_FRAME_CORO_ROOT) != 0;
#endif
      KosDynFrame_FN(frame) = NULL;
      int cached = KosFunction_CacheFrame(fn, frame);
      Py_DECREF(fn);
      if (cached) {
#if KOS_TRACE_EVENTS
        if (coro_root)
          KOS_TRACE_EVENTS_INC(KOS_TE_CORO_FRAME_TO_CACHE);
#endif
        return;
      }
    }
  }

  Py_XDECREF((PyObject *) KosDynFrame_CODE(frame));
  KosDynFrame_CODE(frame) = NULL;

  kos_dynnode_return_to_freelist(frame);
}


static int dynnode_to_dict_frame(KosDynNode *node, PyObject *data) {

  if (snapshot_set_uint(data, "pc",
                        kos_insn_pc(KosDynFrame_PC((KosDynFrame *) node))) < 0)
    return -1;
  if (snapshot_set_uint(data, "acting_pc",
                        kos_insn_pc(KosDynFrame_ACTING_PC(
                            (KosDynFrame *) node))) < 0)
    return -1;
  if (snapshot_set_uint(data, "frame_flags",
                        KosDynFrame_FLAGS((KosDynFrame *) node)) < 0)
    return -1;
  if (snapshot_set_obj(data, "code", (PyObject *) KosDynFrame_CODE((KosDynFrame *) node)) < 0)
    return -1;
  {
    const char *rname = KosDynFrame_RESUME_NAME((KosDynFrame *) node);
    PyObject *name = rname ? PyUnicode_FromString(rname) : NULL;
    int r;
    if (rname && ! name)
      return -1;
    r = snapshot_set_obj(data, "resume_name", name);
    Py_XDECREF(name);
    if (r < 0)
      return -1;
  }
  return 0;
}


/**
   Push a new frame with code and ns as dyn_top and the live frame. Callers: eval
   when entering a Python function.
*/
KosDynFrame *kos_dyn_push_frame(
    KosContext *ctx,
    KosCode *code,
    PyObject *ns) {

  if (unlikely(kos_eval_check_frame_room(
          ctx, KosContext_FRAME(ctx), 1) < 0)) {
    Py_XDECREF(ns);
    return NULL;
  }
  return kos_dyn_push_frame_unchecked(ctx, code, ns);
}


/**
   kos_dyn_push_frame with the frame-room check left to the caller: the
   simple call arms verify room once before probing the frame cache, so
   their miss install must not test it again.
*/
KosDynFrame *kos_dyn_push_frame_unchecked(
    KosContext *ctx,
    KosCode *code,
    PyObject *ns) {

  KosDynFrame *cur = KosContext_FRAME(ctx);

  // CONTEXT: dirty, touches context directly
  KosDynFrame *frame = kos_dynframe_new(KosContext_DYN_TOP(ctx), code, ns);
  if (! frame)
    return NULL;

  /* Inherit demand extent from the current executing frame so that every
     child frame on the demand path carries the flag directly, enabling O(1)
     checks in kos_eval_in_demand without walking the dynchain. */
  if (cur) {
    if (KosDynFrame_FLAGS(cur) & KOS_FRAME_DEMAND_ANY)
      KosDynFrame_FLAGS(frame) |= KOS_FRAME_DEMAND_INHERITED;
    KosDynFrame_DEPTH(frame) = KosDynFrame_DEPTH(cur) + 1;
  }

  /* Inline retarget, specialized from kos_dyn_resync_after_push for a
     fresh FRAME node: flush the outgoing frame's live PCs, then load
     every live register directly from the new frame (its pc is the
     entry from kos_dynframe_new). Mirror of the return-side inline
     retarget in eval_plain_return. */
  if (cur)
    KosContext_FlushLiveRegsToFrame(ctx);
  kos_dyn_stamp_installed_segment(KosDynNode_STACK((KosDynNode *) frame),
                                  KosContext_BLOCK(ctx));
  KosDynFrame_BACK_FRAME(frame) = (KosDynNode *) cur;
  KosContext_DYN_TOP(ctx) = (KosDynNode *) frame;
  KosContext_LoadFrame(ctx, frame, &KosDynNode_STACK((KosDynNode *) frame),
                       KosDynNode_NS((KosDynNode *) frame));

  return frame;
}


/**
   Allocate the frame of an aside: one that takes no arguments and runs
   aside, a code, over ns, with no function around it. With owns_ns
   unset, ns is the namespace live where the aside was run, and the
   frame holds it as its fill, as a native frame does. With owns_ns
   set, ns was built from the aside's spec: the frame introduces it
   and carries KOS_DYN_CAP_OWNS_NS, so the collector learns what an
   unrevealed one holds through this frame. Either way ns is not
   measured against the code again: the build of the code that runs
   the aside checked the two.
   Its return is any frame's. Every frame field is written, since the
   general free and clone read them all. base is the frame the aside
   stands above once linked, the source of its depth and demand flag,
   or NULL when it will stand on a prompt at the root of a context;
   parent is the node it is linked on, or NULL for one linked later.
   aside is borrowed; ns is consumed, on failure too: the frame holds
   the caller's reference. Callers: kos_dyn_push_aside,
   kos_abort_to_prompt.
   Returns the frame, or NULL with PyErr set.
*/
KosDynFrame *kos_dynframe_new_aside(
    KosDynNode *parent,
    KosDynFrame *base,
    KosCode *aside,
    PyObject *ns,
    int owns_ns) {

  KosDynFrame *frame = kos_dynnode_alloc(KOS_DYN_FRAME);
  KosOp *entry = kos_code_entry(aside);

  if (! frame) {
    Py_DECREF(ns);
    return NULL;
  }

  kos_dynnode_init(frame, KOS_DYN_FRAME, parent,
                   owns_ns ? KOS_DYN_CAP_OWNS_NS : 0);
  Py_INCREF(aside);
  KosDynFrame_CODE(frame) = aside;  /* owned */
  KosDynFrame_PC(frame) = entry;
  KosDynFrame_ACTING_PC(frame) = entry;
  kos_dynnode_use_inline_segment((KosDynNode *) frame);
  KosDynFrame_NS(frame) = ns;  /* owned fill, the caller's reference */
  KosDynFrame_FLAGS(frame) =
      base && (KosDynFrame_FLAGS(base) & KOS_FRAME_DEMAND_ANY)
          ? KOS_FRAME_DEMAND_INHERITED : 0;
  kos_dynframe_note_parent(frame);
  KosDynFrame_DEPTH(frame) = base ? KosDynFrame_DEPTH(base) + 1 : 1;
  KosDynFrame_CACHE_SLOT(frame) = NULL;
  KosDynFrame_RESUME_KIND(frame) = NULL;
  KosDynFrame_RESUME_STATE(frame) = NULL;
  KosDynFrame_FN(frame) = NULL;
  KosDynFrame_BACK_FRAME(frame) = (KosDynNode *) base;
  return frame;
}


/**
   Push a frame that runs aside over ns, the namespace live at the
   instruction that runs it, as dyn_top and the live frame. The build
   of the code that runs the aside checked the aside's spec against
   the scope of that instruction. Callers:
   opcode RESET, for the body it runs above its prompt, with the live
   namespace; the wind node, for a segment, with the one live at its
   PUSH_WIND. Returns the frame, or NULL with PyErr set.
*/
KosDynFrame *kos_dyn_push_aside(
    KosContext *ctx,
    KosCode *aside,
    PyObject *ns) {

  KosDynFrame *cur = KosContext_FRAME(ctx);
  KosDynFrame *frame;

  if (unlikely(kos_eval_check_frame_room(ctx, cur, 1) < 0))
    return NULL;

  /* the frame takes the reference; ns is read through it below */
  frame = kos_dynframe_new_aside(KosContext_DYN_TOP(ctx), cur, aside,
                                 Py_NewRef(ns), 0);
  if (! frame)
    return NULL;

  KosContext_FlushLiveRegsToFrame(ctx);
  kos_dyn_stamp_installed_segment(KosDynNode_STACK((KosDynNode *) frame),
                                  KosContext_BLOCK(ctx));
  KosContext_DYN_TOP(ctx) = (KosDynNode *) frame;
  KosContext_LoadFrame(ctx, frame, &KosDynNode_STACK((KosDynNode *) frame),
                       ns);
  return frame;
}


/**
   Push frame with NULL code/ns (placeholder). Callers: setup paths needing a
   frame before code is bound.
*/
KosDynFrame *kos_dyn_push_frame_empty(KosContext *ctx) {
  return kos_dyn_push_frame(ctx, NULL, NULL);
}


/**
   Push a frame for a native program: no code, and the namespace slot
   holds a reference to the empty namespace. A native frame introduces
   no scope and reads no name, so the fill only keeps the live register
   from being NULL while the frame is current, and the empty namespace
   says exactly that: nothing is visible through it and nothing can be
   stored through it.
*/
KosDynFrame *kos_dyn_push_frame_native(KosContext *ctx) {

  PyObject *empty = KosNamespace_Empty();

  if (! empty)
    return NULL;
  Py_INCREF(empty);
  return kos_dyn_push_frame(ctx, NULL, empty);
}



/**
   Offer a detached native-program frame to a holder's one-frame
   cache: strip it to an inert allocation and store it in *cache when
   the slot is empty. The namespace slot holds only an owned reference
   to the empty namespace (kos_dyn_push_frame_native) and is released
   here; a frame with code or a cache-participation fn is not a
   native-program frame and takes the ordinary free instead.
*/
int kos_dynframe_cache_inert(KosDynFrame *frame, KosDynFrame **cache) {

  if (*cache
      || KosDynFrame_CODE(frame)
      || KosDynFrame_FN(frame)
      || ! KosDynFrame_STACK(frame))
    return 0;

  Py_CLEAR(KosDynFrame_NS(frame));
  KosDynFrame_CACHE_SLOT(frame) = NULL;
  kos_dynframe_clear_resume(frame);

  KosStack_Clear(&KosDynFrame_STACK(frame));
  KosSegment_BACK(KosDynFrame_STACK(frame)) = NULL;
  KosDynFrame_BACK_FRAME(frame) = NULL;

  KosDynNode_PARENT(frame) = NULL;
  KosDynNode_FLAGS(frame) = KOS_DYNF_NONE;
  /* The caps a fresh code-less FRAME node gets from kos_dynframe_new
     (a frame's own and no more: the fill it will carry is not an
     introduced scope), so the reinstall is indistinguishable from a
     new allocation. */
  KosDynNode_CAPS(frame) &= ~KOS_DYN_CAP_OWNS_NS;
  KosDynFrame_PC(frame) = NULL;
  KosDynFrame_ACTING_PC(frame) = NULL;
  KosDynFrame_FLAGS(frame) = 0;

  *cache = frame;
  return 1;
}


/**
   Drop the discardable extent nodes open above frame, the ones that
   carry KOS_DYN_CAP_DISCARDABLE (NS, LOOP, FOREACH), in preparation
   for tail-call frame reuse.  These are the extents tail-call
   promotion allows a call through: their uninstall is pure reference
   release, and it must happen here because the reused frame never
   reaches their POP_* instructions.  Any other node above the frame
   is a miscompiled or hand-assembled tail site and fails loudly
   rather than discarding an extent whose uninstall behavior must run.

   The out-of-line half of kos_dyn_teardown_to_frame, reached only when
   something is open above the frame.

   :return: 0 on success (DYN_TOP == frame), -1 with an exception set
*/
int kos_dyn_teardown_extents_to_frame(KosContext *ctx, KosDynFrame *frame) {
  KosDynNode *top = KosContext_DYN_TOP(ctx);

  while (top && top != (KosDynNode *) frame) {
    KosDynNode *parent;

    if (! KosDynNode_HAS_CAP(top, KOS_DYN_CAP_DISCARDABLE)) {
      PyErr_Format(PyExc_RuntimeError,
                   "tail call through non-discardable %s extent",
                   kos_dynnode_kind_name(KosDynNode_KIND(top)));
      return -1;
    }

    parent = KosDynNode_PARENT(top);
    kos_dyn_commit_dyn_top(ctx, parent);
    KosDynNode_PARENT(top) = NULL;
    kos_dynnode_free(top);
    top = parent;
  }

  if (! top) {
    PyErr_SetString(PyExc_RuntimeError,
                    "tail-call frame not on the dynamic chain");
    return -1;
  }

  return 0;
}


/**
   Empty a frame for the tail call that reuses it: its operands, its
   resume and its function reference are released, and its pcs
   cleared. Of its flags the demand marks and the parent-is-frame
   record stay. Its namespace and code stay on it. Releasing either
   can run a finalizer that reads the context, so the install that
   follows (KosContext_SetFrameCodeAndNamespace) writes the callee's
   over them and releases them after.
*/
void kos_dynframe_reset_for_tail(KosDynFrame *frame) {
  if (! frame)
    return;

  KosStack_Clear(&KosDynFrame_STACK(frame));

  KosDynFrame_PC(frame) = NULL;
  KosDynFrame_ACTING_PC(frame) = NULL;
  kos_dynframe_clear_resume(frame);
  /* The frame keeps its place on the chain, so the demand marks and
     the parent-is-frame record that kos_return_deliver tests stay.
     Neither the teardown before this nor the install after it writes
     the frame's parent. A reset that moved the frame would have to
     call kos_dynframe_note_parent. The other flags describe the
     resume and cache slot cleared here, or are the trace's. */
  KosDynFrame_FLAGS(frame) &=
      (KOS_FRAME_DEMAND_ANY | KOS_FRAME_PARENT_IS_FRAME);
  KosDynFrame_CACHE_SLOT(frame) = NULL;
  /* the frame is being repurposed for a different function */
  Py_CLEAR(KosDynFrame_FN(frame));
}


void kos_dyn_swap_frame_for_tail(KosContext *ctx, KosDynFrame *ready) {

  KosDynFrame *live = KosContext_FRAME(ctx);
  KosDynNode *live_node = (KosDynNode *) live;
  KosDynNode *ready_node = (KosDynNode *) ready;

  /* the same parent, so the same skip link; a frame carries no skip
     bit, so no node names the one going away */
  KosDynNode_PARENT(ready_node) = KosDynNode_PARENT(live_node);
  KosDynNode_SKIP(ready_node) = KosDynNode_SKIP(live_node);
  KosDynNode_NODE_ID(ready_node) = 0;
  /* the demand marks and the parent-kind record are the live frame's,
     the same parent; assigned, not merged, so a ready frame that
     arrived with either bit set does not keep it */
  KosDynFrame_FLAGS(ready) =
      (KosDynFrame_FLAGS(ready)
       & ~(KOS_FRAME_DEMAND_ANY | KOS_FRAME_PARENT_IS_FRAME))
      | (KosDynFrame_FLAGS(live)
         & (KOS_FRAME_DEMAND_ANY | KOS_FRAME_PARENT_IS_FRAME));
  KosDynFrame_DEPTH(ready) = KosDynFrame_DEPTH(live);
  KosDynFrame_BACK_FRAME(ready) = KosDynFrame_BACK_FRAME(live);
  KosSegment_BACK(KosDynNode_STACK(ready_node)) =
      KosSegment_BACK(KosDynNode_STACK(live_node));

  KosContext_DYN_TOP(ctx) = ready_node;
  KosContext_LoadFrame(ctx, ready, &KosDynNode_STACK(ready_node),
                       KosDynNode_NS(ready_node));

  /* unlinked and no longer named by any register, the live frame goes:
     its block clear drops the call's window, and its release offers it
     to its own function's cache */
  KosDynNode_PARENT(live_node) = NULL;
  KosDynFrame_BACK_FRAME(live) = NULL;
  kos_dynframe_free(live);
}


/**
   Pop top if it is a FRAME; refresh the live frame. Does not run full uninstall
   (no extent teardown). Callers: simple frame exit when no extra nodes on top.
*/
int kos_dyn_pop_frame(KosContext *ctx) {
  if (! KosContext_DYN_TOP(ctx)) {
    PyErr_SetString(PyExc_RuntimeError, "no node to pop");
    return -1;
  }

  if (! KosDynNode_IS_FRAME(KosContext_DYN_TOP(ctx))) {
    PyErr_SetString(PyExc_RuntimeError, "top node is not a frame");
    return -1;
  }

  {
    KosDynNode *old_top = KosContext_DYN_TOP(ctx);
    KosDynNode *parent = KosDynNode_PARENT(old_top);

    kos_dyn_commit_dyn_top(ctx, parent);
    kos_dynnode_free(old_top);
  }

  return 0;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_FRAME: visit the code and fn references, and
   the resume state through its kind.  The frame's namespace and
   operand segment are visited generically by kos_dynnode_traverse.
*/
static int dynnode_traverse_frame(KosDynNode *node, visitproc visit, void *arg) {
  KosDynFrame *frame = (KosDynFrame *) node;
  Py_VISIT(KosDynFrame_CODE(frame));
  Py_VISIT(KosDynFrame_FN(frame));
  return kos_resume_traverse(KosDynFrame_RESUME_KIND(frame),
                             KosDynFrame_RESUME_STATE(frame), visit, arg);
}


/* === Frame depth === */


unsigned kos_dyn_frame_count(KosDynNode *top, KosDynNode *base) {

  unsigned count = 0;
  KosDynNode *node;

  for (node = top; node && node != base; node = KosDynNode_PARENT(node)) {
    if (KosDynNode_IS_FRAME(node))
      count++;
  }
  return count;
}


void kos_dyn_renumber_frames_counted(
    KosDynNode *top,
    KosDynNode *base,
    unsigned base_depth,
    unsigned count) {

  /* Top-down walk: the topmost frame sits count above the base. */
  unsigned depth = base_depth + count;
  KosDynNode *node;

  for (node = top; node && node != base; node = KosDynNode_PARENT(node)) {
    if (KosDynNode_IS_FRAME(node))
      KosDynFrame_DEPTH(node) = (uint16_t) depth--;
  }
}


// The end.
