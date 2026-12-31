/* Included by transform.c -- pairwise */


/**
   koskari/lib/transform/pairwise.c

   KosPairwise: a native lazy pairwise over one source, duck-typed
   against itertools.pairwise, implemented as a KosIter provider on
   the shared transform body (transform.c). This unit holds only the
   pairwise step and the resume chain it arms.

   A provider with no callable at all: the argument tuple is
   just the source, and nothing is applied per element. The previous
   element outlives the step that fetched it, so it is this provider's
   own field rather than base.pending, which ki_finish clears at every
   step completion.

   The first step fetches twice and every step after it fetches once,
   so the driven path is the same flattened shape zip uses: one loop
   that leaves only for a fetch that suspends and re-enters where it
   left off, the held element deciding which of the two it is on.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


typedef struct KosPairwise {
  KosTransform base;
  PyObject *held;   /* the previous element, paired with the next one;
                       NULL until the first fetch primes it */
} KosPairwise;


/* === the step's CPS resumes === */


/* the resume kinds: one static record per resume function, its
   name and lifecycle; the step clear releases the record's busy mark
   and pending value when the frame is torn down mid-step */
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult pairwise_resume_deliver(
    KosContext *ctx, void *state, PyObject *value);
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult pairwise_resume_fetch(
    KosContext *ctx, void *state, PyObject *value);

KOS_TRANSFORM_STEP_KIND_AS_IS(pairwise_resume_deliver_kind, "pairwise-step",
    pairwise_resume_deliver);
KOS_TRANSFORM_STEP_KIND_AS_IS(pairwise_resume_fetch_kind, "pairwise-step",
    pairwise_resume_fetch);


/**
   FETCH: request the next source element. Always entered with a NULL
   value -- either cold, from the driven-source install, or from
   pairwise_resume_deliver after the fetch that primed the pair:
   every fetch here is a request.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult pairwise_resume_fetch(
    KosContext *ctx, void *state, PyObject *value) {

  KosTransform *t = (KosTransform *) state;

  (void) value;

  if (PyErr_Occurred())
    return kos_transform_decline(ctx, t);

  {
    KosOpResult r = KosContext_NextResumeRequest(
        ctx, &t->src, &pairwise_resume_deliver_kind, NULL, t);
    RESULT_ENTRY(ctx, r, &pairwise_resume_deliver_kind, t);
  }
}


/**
   DELIVER: the first element of a cold step primes the pair and
   fetches again; any later one completes the step as the second half
   of a pair and becomes the held element. element is consumed.

   A NULL element arrives with the source's exception pending. When
   that is StopIteration the source is spent: release the held element
   and mark the provider closed, as the sync branch of the step does,
   before the raise carries the exhaustion to the stepping node.
*/
static KOS_NOINLINE KOS_PRESERVE_NONE KosOpResult pairwise_resume_deliver(
    KosContext *ctx, void *state, PyObject *element) {

  KosPairwise *p = (KosPairwise *) state;
  KosTransform *t = &p->base;
  PyObject *row;

  if (kos_transform_fetched(ctx, t, &t->src, element))
    Py_CLEAR(p->held);

  if (! element)
    return kos_transform_decline(ctx, t);

  if (! p->held) {
    p->held = element;  /* steals */
    RESUME_HOP(&pairwise_resume_fetch_kind, ctx, p, NULL);
  }

  row = PyTuple_New(2);
  if (! row) {
    Py_DECREF(element);
    return EVAL_RAISE();
  }

  /* the row takes the reference p->held had to the previous element,
     and a new one to element, whose own p->held takes: nothing is
     released, and no code runs between the three stores */
  PyTuple_SET_ITEM(row, 0, p->held);
  PyTuple_SET_ITEM(row, 1, Py_NewRef(element));
  p->held = element;  /* steals */

  RESULT_FRAME_RETURN(ctx, row, &t->cached_frame);
}


/* === the step === */


static KosIterStepResult pairwise_step_body(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out) {

  KosPairwise *p = (KosPairwise *) self;
  KosTransform *t = &p->base;
  KosDynNode *pre_top = KosContext_DYN_TOP(ctx);

  {
    PyObject *element;
    PyObject *row;

    /* Prime the pair on the first step. A source of fewer than two
       elements never yields, exactly as Python's does. */
    if (! p->held) {
      KOS_TRANSFORM_FETCH(ctx, t, &t->src, &pairwise_resume_fetch_kind,
                          pre_top, out, p->held);
    }

    /* The fetch runs the source's __next__, which is arbitrary code.
       A step of this pairwise from inside it is refused as busy, but
       this step still pairs from its own reference to the previous
       element and does not rest it on p->held alone. */
    PyObject *held = p->held;
    Py_INCREF(held);

    switch (kos_transform_next_or_defer(
        ctx, t, &t->src, &pairwise_resume_fetch_kind, &element)) {
      case KOS_IREQ_DELIVERED:
        break;
      case KOS_IREQ_EXHAUSTED:
        Py_DECREF(held);
        Py_CLEAR(p->held);
        t->closed = 1;
        *out = NULL;
        return KOS_ITER_EXHAUSTED;
      case KOS_IREQ_CONTINUES:
        /* the held element stays primed for pairwise_resume_deliver */
        Py_DECREF(held);
        return KOS_ITER_INSTALLED_VALUE;
      default:
        Py_DECREF(held);
        return kos_transform_step_abort(ctx, t, pre_top);
    }

    row = PyTuple_New(2);
    if (! row) {
      Py_DECREF(held);
      Py_DECREF(element);
      return KOS_ITER_ERROR;
    }

    /* the row takes this step's own reference to the previous element,
       held across the fetch above, and a new one to element; p->held
       still releases the one it had, after the row holds its own */
    PyTuple_SET_ITEM(row, 0, held);
    PyTuple_SET_ITEM(row, 1, Py_NewRef(element));
    Py_XSETREF(p->held, element);  /* steals */

    *out = row;
    return KOS_ITER_VALUE;
  }

}


static KosIterStepResult pairwise_iter_step(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out) {

  return kos_transform_step(ctx, self, send_val, out, pairwise_step_body);
}


/* === the type === */


static const KosTransformSpec pairwise_spec = {
  .has_callable = 0,
  .none_means = KOS_TF_NONE_REJECT,
};


static PyObject *kospairwise_new(
    PyTypeObject *type,
    PyObject *args,
    PyObject *kwds) {

  return kos_transform_new(type, args, kwds, &pairwise_spec);
}


static int pairwise_traverse(PyObject *self, visitproc visit, void *arg) {

  KosPairwise *p = (KosPairwise *) self;

  Py_VISIT(p->held);
  return kos_transform_traverse(self, visit, arg);
}


static int pairwise_clear(PyObject *self) {

  KosPairwise *p = (KosPairwise *) self;

  Py_CLEAR(p->held);
  return kos_transform_clear(self);
}


KosEvaluatedTypeObject KosPairwiseType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)

    .tp_name = "koskari.lib.pairwise",
    .tp_basicsize = sizeof(KosPairwise),
    .tp_itemsize = 0,
    .tp_dealloc = kos_transform_dealloc,
    .tp_repr = kos_transform_repr,
    .tp_as_async = &kos_transform_async_methods,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC,
    .tp_doc = "KosPairwise(iterable) - native lazy pairwise; iterable "
              "both asynchronously (ambient await, koskari-flattened) "
              "and synchronously (demand path)",
    .tp_traverse = pairwise_traverse,
    .tp_clear = pairwise_clear,
    .tp_iter = KosIterAdapt_PyIter,
    .tp_methods = kos_transform_methods,
    .tp_new = kospairwise_new,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_iter = {
    .ki_step = pairwise_iter_step,
    .ki_throw = kos_transform_throw,
    .ki_close = kos_transform_close,
    .ki_finish = kos_transform_finish,
    .ki_pyctx = kos_transform_pyctx,
    .ki_busy = kos_transform_busy,
    .ki_pyctx_recyclable = 1,
  },
};


// The end.
