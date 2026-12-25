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
   KosDemandIterator: the demand iterator, a one-source provider that
   steps its source on the demand path whoever steps it. This is the
   fragment of transform.c that owns the provider; it is included
   there and is not a translation unit of its own.

   Every step, send, throw and close is an ordinary request on the
   source made from the step's own frame, which carries
   KOS_FRAME_DEMAND. Frames pushed above it inherit the mark, so a
   wait anywhere in the source's step meets the evaluator's demand
   guard. A source of any kind is served by the request: a provider, a
   Python iterator of either protocol, an instance of a Koskari class.

   To Python it is a sync iterator and nothing else: __iter__
   returning itself, __next__, send, throw and close, each stepped
   through the own-iterator adapters (iterate.c).

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


/* === the step's CPS resumes === */


static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_step(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_throw(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_close(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_deliver(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_closing(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_closed(
    KosContext *ctx, void *state, PyObject *value);

KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_step_kind,
    "demand-iter-step", demand_iter_resume_step);
KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_throw_kind,
    "demand-iter-step", demand_iter_resume_throw);
KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_close_kind,
    "demand-iter-step", demand_iter_resume_close);
KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_deliver_kind,
    "demand-iter-step", demand_iter_resume_deliver);
KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_closing_kind,
    "demand-iter-step", demand_iter_resume_closing);
KOS_TRANSFORM_STEP_KIND_AS_IS(demand_iter_resume_closed_kind,
    "demand-iter-step", demand_iter_resume_closed);


/**
   STEP: request the source's next element, or send it the value the
   step holds. Always entered with a NULL value, cold from the step's
   install.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_step(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;
  KosOpResult r;

  (void) value;

  if (PyErr_Occurred())
    return kos_transform_decline(ctx, t);

  if (t->pending) {
    /* borrowed for the one request; the step's finish releases it */
    t->src.send = t->pending;
    r = KosContext_SendResumeRequest(
        ctx, &t->src, NULL, &demand_iter_resume_deliver_kind, NULL, t);
    t->src.send = NULL;
  } else {
    r = KosContext_NextResumeRequest(
        ctx, &t->src, &demand_iter_resume_deliver_kind, NULL, t);
  }

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &demand_iter_resume_deliver_kind, t);
}


/**
   THROW: throw the exception the step holds into the source. A
   provider already finished took nothing, and what was thrown is
   raised in place of its end.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_throw(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;
  PyObject *exc;
  KosOpResult r;

  (void) value;

  if (PyErr_Occurred())
    return kos_transform_decline(ctx, t);

  exc = Py_NewRef(t->pending);
  r = KosContext_ThrowResumeRequest(
      ctx, &t->src, (PyObject *) Py_TYPE(exc), exc,
      &demand_iter_resume_deliver_kind, NULL, t);
  if (t->src.kind == KOS_IREQ_KIND_PROVIDER
      && r.kind == KOS_RES_RESUME && ! r.val
      && PyErr_ExceptionMatches(PyExc_StopIteration)) {
    PyErr_Clear();
    PyErr_SetObject((PyObject *) Py_TYPE(exc), exc);
  }
  Py_DECREF(exc);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, &demand_iter_resume_deliver_kind, t);
}


/**
   CLOSE: close the source by its kind, a provider through the
   GeneratorExit and anything else through its close or aclose.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_close(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;
  const KosResumeKind *used = &demand_iter_resume_closed_kind;
  KosOpResult r;

  (void) value;

  if (PyErr_Occurred())
    return kos_transform_decline(ctx, t);

  r = KosContext_CloseResumeRequest(
      ctx, &t->src, NULL, &demand_iter_resume_closing_kind,
      &demand_iter_resume_closed_kind, t, &used);

  if (r.kind == KOS_RES_REPROLOGUE)
    RESULT_REPROLOGUE(ctx);
  RESULT_ENTRY(ctx, r, used, t);
}


/**
   DELIVER: the source's answer to a step, a send or a throw. An
   element completes the step. A NULL arrives with the source's
   exception pending: its end, or a GeneratorExit it let through,
   closes the demand iterator before the raise carries it on.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_deliver(
    KosContext *ctx, void *state, PyObject *element) {

  KosTransform *t = (KosTransform *) state;

  if (kos_transform_fetched(ctx, &t->src, element))
    t->closed = 1;

  if (! element) {
    if (PyErr_ExceptionMatches(PyExc_GeneratorExit))
      t->closed = 1;
    return kos_transform_decline(ctx, t);
  }

  RESULT_FRAME_RETURN(ctx, element, &t->cached_frame);
}


/* The close is done: the demand iterator is closed, and the
   GeneratorExit the step holds propagates as a throw's success
   shape. */
static KosOpResult demand_iter_close_done(KosContext *ctx, KosTransform *t) {

  PyObject *exc = t->pending;

  t->closed = 1;
  if (exc)
    PyErr_SetObject((PyObject *) Py_TYPE(exc), exc);
  else
    PyErr_SetNone(PyExc_GeneratorExit);
  return kos_transform_decline(ctx, t);
}


/**
   CLOSING: a provider source's answer to the GeneratorExit
   (kos_iter_close_outcome).
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_closing(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;

  if (kos_iter_close_outcome(&t->src, value) < 0)
    return kos_transform_decline(ctx, t);

  return demand_iter_close_done(ctx, t);
}


/**
   CLOSED: what a Python source's close or aclose returned is
   released; what it raised declines.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult demand_iter_resume_closed(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;

  if (! value)
    return kos_transform_decline(ctx, t);
  Py_DECREF(value);

  return demand_iter_close_done(ctx, t);
}


/* === the suite === */


/**
   Install the step's frame with resume, marked KOS_FRAME_DEMAND so
   the request it makes and every frame above it are on the demand
   path, and hold payload (the value sent or the exception thrown,
   borrowed, or NULL) for the resume.
*/
static KosIterStepResult demand_iter_install(
    KosContext *ctx,
    KosTransform *t,
    const KosResumeKind *resume,
    PyObject *payload) {

  KosDynNode *pre_top = KosContext_DYN_TOP(ctx);
  KosIterStepResult r = kos_transform_stage(ctx, t, NULL, resume, pre_top);

  if (r != KOS_ITER_INSTALLED_VALUE)
    return r;

  KosDynFrame_FLAGS(KosContext_FRAME(ctx)) |= KOS_FRAME_DEMAND;
  t->pending = Py_XNewRef(payload);
  return r;
}


static KosIterStepResult demand_iter_step_body(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out) {

  KosTransform *t = (KosTransform *) self;
  KosDynFrame *frame = KosContext_FRAME(ctx);

  /* a caller on the demand path already, with nothing to send: the
     fetch every provider makes, its frames inheriting the mark */
  if (! send_val && frame
      && (KosDynFrame_FLAGS(frame) & KOS_FRAME_DEMAND_ANY)) {
    KosDynNode *pre_top = KosContext_DYN_TOP(ctx);
    PyObject *element;

    KOS_TRANSFORM_FETCH(ctx, t, &t->src, &demand_iter_resume_step_kind,
                        pre_top, out, element);
    *out = element;
    return KOS_ITER_VALUE;
  }

  return demand_iter_install(ctx, t, &demand_iter_resume_step_kind,
                             send_val);
}


/**
   ki_step: one step of the source, or a send into it. The shared
   entry's rules but for the send, which the source is given.
*/
static KosIterStepResult demand_iter_step(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out) {

  KosTransform *t = (KosTransform *) self;
  KosIterStepResult result;

  if (t->closed) {
    *out = NULL;
    return KOS_ITER_EXHAUSTED;
  }

  if (kos_transform_busy(self, NULL))
    return KOS_ITER_ERROR;

  if (send_val == Py_None)
    send_val = NULL;
  if (send_val && t->src.kind == KOS_IREQ_KIND_UNACQUIRED) {
    PyErr_SetString(PyExc_TypeError,
                    "can't send non-None value to a just-started"
                    " DemandIterator");
    return KOS_ITER_ERROR;
  }

  t->busy = KOS_TF_STEPPING;
  result = demand_iter_step_body(ctx, self, send_val, out);

  if (result != KOS_ITER_INSTALLED && result != KOS_ITER_INSTALLED_VALUE)
    t->busy = KOS_TF_IDLE;

  return result;
}


/**
   ki_throw: the exception thrown into the source, a GeneratorExit
   closing it by its kind. A demand iterator that is closed, or whose
   source was never acquired, has nothing to throw into: it is closed
   and the exception raised.
*/
static KosIterStepResult demand_iter_throw(
    KosContext *ctx,
    PyObject *self,
    PyObject *throw_typ,
    PyObject *throw_exc,
    PyObject **out) {

  KosTransform *t = (KosTransform *) self;
  PyObject *exc = NULL;
  KosIterStepResult result;

  (void) out;

  if (kos_transform_busy(self, NULL))
    return KOS_ITER_ERROR;

  if (t->closed || ! t->src.iter
      || t->src.kind == KOS_IREQ_KIND_UNACQUIRED) {
    (void) kos_transform_close(self);
    PyErr_SetObject(throw_typ, throw_exc);
    return KOS_ITER_ERROR;
  }

  if (throw_exc && PyExceptionInstance_Check(throw_exc)) {
    exc = Py_NewRef(throw_exc);
  } else {
    exc = throw_exc ? PyObject_CallOneArg(throw_typ, throw_exc)
                    : PyObject_CallNoArgs(throw_typ);
    if (! exc)
      return KOS_ITER_ERROR;
  }

  t->busy = KOS_TF_STEPPING;
  result = demand_iter_install(
      ctx, t,
      PyErr_GivenExceptionMatches(exc, PyExc_GeneratorExit)
          ? &demand_iter_resume_close_kind
          : &demand_iter_resume_throw_kind,
      exc);
  Py_DECREF(exc);

  if (result != KOS_ITER_INSTALLED_VALUE)
    t->busy = KOS_TF_IDLE;
  return result;
}


/**
   ki_close: with no evaluator to make the request in, the source is
   closed as what cannot be awaited is (kos_iter_close), and let go
   of. The source's close runs its cleanup, which can reach this
   iterator, so the busy mark is held across it as a step holds it: a
   step or a close arriving from the cleanup is refused, and the
   source stays the iterator's until its close has returned.
*/
static int demand_iter_close(PyObject *self) {

  KosTransform *t = (KosTransform *) self;

  if (t->busy)
    return 0;

  if (! t->closed && t->src.iter
      && t->src.kind != KOS_IREQ_KIND_UNACQUIRED) {
    t->busy = KOS_TF_STEPPING;
    kos_iter_close(t->src.iter);
    t->busy = KOS_TF_IDLE;
  }

  return kos_transform_close(self);
}


/* === the type === */


static const KosTransformSpec demand_iter_spec = {
  .has_callable = 0,
  .none_means = KOS_TF_NONE_REJECT,
};


static PyObject *demand_iter_new(
    PyTypeObject *type,
    PyObject *args,
    PyObject *kwds) {

  return kos_transform_new(type, args, kwds, &demand_iter_spec);
}


PyObject *KosDemandIterator_New(PyObject *iterable) {

  PyTypeObject *type = KOS_EVALUATED_PYTYPE(KosDemandIteratorType);
  KosTransform *t = (KosTransform *) type->tp_alloc(type, 0);

  if (! t)
    return NULL;

  if (kos_transform_init_one(t, NULL, iterable)) {
    Py_DECREF(t);
    return NULL;
  }
  return (PyObject *) t;
}


static PyObject *demand_iter_self(PyObject *self) {

  return Py_NewRef(self);
}


/* send, throw, close and __next__ are native methods the iteration
   unit adds (KosIterAdapt_AddOwnMethods); __next__ is there from the
   slot. */
static PyMethodDef demand_iter_methods[] = {
  KOS_NATIVE_RESERVE("send"),
  KOS_NATIVE_RESERVE("throw"),
  KOS_NATIVE_RESERVE("close"),
  { NULL, NULL, 0, NULL },
};


KosEvaluatedTypeObject KosDemandIteratorType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.DemandIterator",
    .tp_basicsize = sizeof(KosTransform),
    .tp_itemsize = 0,
    .tp_dealloc = kos_transform_dealloc,
    .tp_repr = kos_transform_repr,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    .tp_doc = "DemandIterator(iterable) - a synchronous iterator over "
              "iterable whose every step runs on the demand path, "
              "whoever steps it",
    .tp_traverse = kos_transform_traverse,
    .tp_clear = kos_transform_clear,
    .tp_iter = demand_iter_self,
    .tp_iternext = KosIterAdapt_Next,
    .tp_methods = demand_iter_methods,
    .tp_new = demand_iter_new,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_iter = {
    .ki_step = demand_iter_step,
    .ki_throw = demand_iter_throw,
    .ki_close = demand_iter_close,
    .ki_finish = kos_transform_finish,
    .ki_pyctx = kos_transform_pyctx,
    .ki_busy = kos_transform_busy,
    .ki_pyctx_recyclable = 1,
  },
};


// The end.
