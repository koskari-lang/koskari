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
  koskari/lib/eval/eval_chain.c

  Context accessors and the transfer goal step; included into eval.c.

  :author: Christopher O'Brien <obriencj@preoccupied.net>
  :license: GNU General Public License v3
*/


/* --- Context accessors and the transfer goal --- */

void KosContext_RaiseThrownAtYield(KosContext *ctx, PyObject *exc) {

  if (kos_dyn_span_handles(KosContext_DYN_TOP(ctx))) {
    KosExc_RaiseChained(exc);
    Py_DECREF(exc);
  } else {
    PyErr_SetRaisedException(exc);
  }
}


int KosContext_ThrowAtYield(KosContext *ctx, PyObject *exc) {

  KosDynFrame *frame = KosContext_FRAME(ctx);
  const KosResumeKind *kind = frame ? KosDynFrame_RESUME_KIND(frame) : NULL;

  /* A delegation in flight: the throw is the delivery, and the throw
     kind takes the exception object as its value, over the same state,
     into the delegate as it is. A GeneratorExit goes the same way, and
     the throw kind closes the delegate with it. */
  if (kind && kind->throw_kind) {
    KosDynFrame_RESUME_KIND(frame) = kind->throw_kind;
    KosContext_StageDelivery(ctx, exc);
    return 1;
  }

  KosContext_RaiseThrownAtYield(ctx, exc);
  return 0;
}


/**
   Give frame code and ns in place of the code and namespace it
   holds. ns is stolen; code is borrowed. The frame, and the namespace
   and block registers when frame is the live one, name the new pair
   before the old pair is released: either release can run a finalizer
   that reads the context, which finds the new namespace there, as it
   does when a tail call swaps frames (kos_dyn_swap_frame_for_tail).
*/
int KosContext_SetFrameCodeAndNamespace(
    KosContext *ctx,
    KosDynFrame *frame,
    KosCode *code,
    PyObject *ns) {

  PyObject *old_ns = KosDynFrame_NS(frame);
  KosCode *old_code = KosDynFrame_CODE(frame);

  KosDynFrame_NS(frame) = ns;
  Py_XINCREF(code);
  KosDynFrame_CODE(frame) = code;
  /* A placeholder became a code frame introducing ns, or a tail reset
     is being refilled: the cap follows the code, as at construction. */
  if (code)
    KosDynNode_CAPS(frame) |= KOS_DYN_CAP_OWNS_NS;
  else
    KosDynNode_CAPS(frame) &= ~KOS_DYN_CAP_OWNS_NS;
  if (KosContext_FRAME(ctx) == frame) {
    KosContext_NAMESPACE(ctx) = ns;
    KosContext_BLOCK(ctx) = &KosDynFrame_STACK(frame);
  }

  Py_XDECREF(old_ns);
  Py_XDECREF((PyObject *) old_code);
  return 0;
}


void KosContext_PythonAwaitClearIter(KosContext *ctx) {
  Py_CLEAR(KosContext_PY_AWAIT_ITER(ctx));
}


PyObject *KosContext_PythonAwaitIter(KosContext *ctx) {
  return KosContext_PY_AWAIT_ITER(ctx);
}


void KosContext_PythonResumeSet(KosContext *ctx, PyObject *val) {

  Py_XDECREF(KosContext_PY_RESUME_INJECT(ctx));
  KosContext_PY_RESUME_INJECT(ctx) = val;
}


static inline int KosContext_PythonResumeTake(
    KosContext *ctx,
    PyObject **out_val) {

  if (out_val)
    *out_val = KosContext_PY_RESUME_INJECT(ctx);
  KosContext_PY_RESUME_INJECT(ctx) = NULL;
  return (out_val && *out_val != NULL) ? 1 : 0;
}


KosEvaluatorToken *KosContext_Token(const KosContext *ctx) {
  if (! ctx)
    return NULL;
  return KosContext_TOKEN(ctx);
}


/**
  Drive the active transfer goal as far as the chain allows and route its
  answer: a step failure enters the raise ingress, an awaitable is tagged
  for the driver, and a foreign cc-unwind's boundary raise, a RAISE
  with ctx->terminal set, goes back as it stands.

  :return: EVAL_NORMAL when no goal remains or the goal is waiting;
           EVAL_REPROLOGUE when a leave or enter installed a frame;
           the yield's own answer, EVAL_RESUME or the terminal
           EVAL_YIELD, when the goal was a generator's yield leaving
           its winders and the last is left, a yield with no generator
           or no consumer raising through the ingress instead;
           EVAL_AWAIT / EVAL_RAISE / EVAL_FATAL otherwise
*/
static KosOpResult kos_eval_drain_goal(KosContext *ctx) {

  KosOpResult r = kos_xfer_goal_drive(ctx);

  if (ctx->terminal)
    return r;

  /* a generator's yield whose last winder is left: the span rests and
     the value is presented, an answer the ingress passes as it is */
  if (r.kind == KOS_RES_YIELD)
    r = eval_goal_yielded(ctx, r.val);
  return kos_eval_walk_outcome(ctx, r);
}


// The end.
