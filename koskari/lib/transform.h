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


#ifndef KOSKARI_TRANSFORM_H
#define KOSKARI_TRANSFORM_H

#include <Python.h>

#include "callable.h"
#include "eval.h"


/**
   KosTransform: the lazy KosIter provider body that every provider
   under transform/ (map, filter, zip and the koskari.itertools set) is
   an instance of. This unit holds everything its providers share: the
   instance layout, one-source construction, the GC and Python
   surfaces, the suite functions other than the step itself, and the
   staging of a resume-carrying frame. Each provider keeps only its own
   step and the resume chain that step arms.

   A provider embeds KosTransform first, sets a larger tp_basicsize,
   and chains its traverse and clear to the base's. Every source is a
   held request, its kind and provider suite classified once at
   acquisition so no step classifies it again; sources beyond the first
   live in storage the provider owns and publishes through the reqs
   view, which the base reads only to release what it holds.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


/**
   The busy mark. A step staged on a frame naming the transform as its
   resume state holds one reference to the transform until ki_finish
   or the step clear, so a holder released while that frame is still
   on a chain -- a containing transform's clear dropping its source --
   cannot free the transform under the frame. A frame on the
   transform's own context holds none (kos_transform_staged).
*/
typedef enum KosTransformBusy {
  KOS_TF_IDLE = 0,
  /* a step runs, or is installed with no frame naming it; the demand
     iterator's close holds it too, across its source's close
     (demand_iter_close) */
  KOS_TF_STEPPING,
  KOS_TF_STAGED,    /* a frame names the transform: one reference held */
  KOS_TF_STAGED_OWN, /* a frame on the transform's own context names
                        it: no reference held (kos_transform_staged) */
} KosTransformBusy;


typedef struct KosTransform {
  PyObject_HEAD
  KosCallShape fn;       /* callable applied per element, shape
                            resolved at construction; cs_callable NULL
                            for filter's None predicate (the element's
                            truthiness decides) */
  KosIterRequest src;    /* arity-1 storage: the acquired iterator
                            (sync or async), owned, set with its kind
                            and provider suite once at acquisition
                            (kos_iter_request_set_next); reqs points
                            here */
  KosIterRequest *reqs;  /* borrowed view of nsrc held requests, never
                            owned: &src at arity 1, else a provider's
                            own storage. A provider retracts the view
                            before releasing that storage, since
                            tp_clear runs while the object is still
                            alive */
  PyObject *pending;     /* value in flight across a suspension --
                            filter's element under test, a partial row
                            -- owned, and cleared at every step
                            completion by ki_finish. State that must
                            outlive a step belongs to the provider */
  KosDynFrame *cached_frame; /* inert frame cached between steps */
  KosContext *ctx;       /* durable drive context (ki_pyctx), created
                            lazily; adapter-recycled, freed with the
                            transform */
  uint16_t nsrc;         /* entries in sources; 0 once retracted */
  uint16_t idx;          /* resume position within a step that fetches
                            more than once; untouched by providers
                            that fetch a single element per step */
  uint8_t closed;        /* exhausted or closed */
  uint8_t busy;          /* KosTransformBusy: a step is in flight, from
                            kos_transform_step entry to its synchronous
                            return, or to ki_finish or the step clear
                            when installed */
} KosTransform;


/**
   What None means in a provider's callable position. A provider that
   substitutes a default for None rather than dropping the callable
   resolves that in its own tp_new; this enum does not carry it.
*/
typedef enum KosTransformNone {
  KOS_TF_NONE_REJECT = 0,  /* None is not callable here: TypeError */
  KOS_TF_NONE_BARE,        /* None means no callable at all, the way
                              filter falls back to truthiness */
} KosTransformNone;


/**
   How a provider's tp_new reads its argument tuple.
*/
typedef struct KosTransformSpec {
  uint8_t has_callable;  /* the leading argument is the callable */
  uint8_t none_means;    /* KosTransformNone; read only when
                            has_callable */
} KosTransformSpec;


/**
   Fill a freshly allocated one-source transform: acquire the iterator
   from iterable, resolve func's call shape when there is one (NULL or
   None leaves the transform with no callable), publish the view over
   the base's own source slot, and reset the step state (pending, cached
   frame, context, closed and busy). The provider's own fields are left
   to it.

   A provider that parses its own argument shape -- trailing bounds, a
   count -- allocates, calls this, then stores its own fields. One
   that takes the plain shape goes through kos_transform_new instead.

   :param t: freshly allocated, zeroed
   :param func: the callable, or NULL/None for none
   :param iterable: borrowed
   :return: 0, or -1 with PyErr set
*/
int kos_transform_init_one(
    KosTransform *t,
    PyObject *func,
    PyObject *iterable);


/**
   Fill a freshly allocated transform whose sources live in storage
   the provider owns: no callable, the base's own source slot empty,
   the view published over that storage, and the step state reset as
   kos_transform_init_one does. The provider acquires into its storage
   before or after this call as it likes; the view is only read once
   the transform steps or closes.

   :param t: freshly allocated, zeroed
   :param reqs: the view, nsrc held requests the provider keeps alive
                until it retracts the view
   :param nsrc: entries in the view
*/
void kos_transform_init_view(
    KosTransform *t,
    KosIterRequest *reqs,
    uint16_t nsrc);


/**
   The shape of a provider over several sources acquired together
   (map, zip, zip-longest, compress): the base and the array of held
   requests that owns the acquired iterators and that the base's view
   points into. A provider with fields of its own embeds this first and
   chains its traverse, clear and dealloc to the multi ones, as a
   one-source provider chains to the base's. A provider that takes one
   source or several (map) is always this shape, with the one-source
   case keeping its request in the base's own slot and srcs NULL.
*/
typedef struct KosTransformMulti {
  KosTransform base;
  /* the nsrc held requests, owning their iterators, the storage the
     base's reqs view points into; traversed and cleared here. NULL
     when the one source lives in the base's slot */
  KosIterRequest *srcs;
  /* a tuple of nsrc elements, one per source, refilled in place for
     each step. zip: the last row emitted, reused while zip alone
     holds it, NULL before the first. map: the argument vector of the
     call, private to the map, allocated at construction when there is
     more than one source and NULL otherwise */
  PyObject *row;
} KosTransformMulti;


/* Store an element at a row position, releasing the item a reused row
   held there; a fresh row's slot is NULL. element is consumed. */
static inline void kos_transform_row_set(
    PyObject *row,
    Py_ssize_t i,
    PyObject *element) {

  PyObject *old = PyTuple_GET_ITEM(row, i);

  PyTuple_SET_ITEM(row, i, element);
  Py_XDECREF(old);
}


/* A row just completed: the collector may have untracked a reused row
   whose items were all untrackable, and the refill can change that,
   so it is tracked again as CPython's zip does. */
static inline void kos_transform_row_retrack(PyObject *row) {
  if (! PyObject_GC_IsTracked(row))
    PyObject_GC_Track(row);
}


/**
   Fill a freshly allocated multi-source transform: acquire every
   iterable of the tuple into the srcs array of held requests and
   publish the view over it.

   :param m: freshly allocated, zeroed
   :param iterables: borrowed tuple, at most UINT16_MAX long
   :return: 0, or -1 with PyErr set
*/
int kos_transform_init_multi(KosTransformMulti *m, PyObject *iterables);



/* The GC of a multi-source provider: the view is retracted before the
   storage it points into goes, since tp_clear runs while the object
   is still alive and the base reads the view whenever it closes. The
   dealloc is kos_transform_dealloc, which clears through tp_clear. */
int kos_transform_multi_traverse(PyObject *self, visitproc visit, void *arg);
int kos_transform_multi_clear(PyObject *self);


/**
   tp_new body for a one-source provider: KIND(func, iterable) when the
   spec declares a callable, KIND(iterable) otherwise. The iterator is
   acquired eagerly with the PUSH_FOREACH preference order: a KosIter
   provider or any iterator passes through as itself, an async iterable
   yields its async iterator, otherwise the sync protocol. The view is
   published over the base's own source slot.

   A multi-source provider acquires into storage it owns and publishes
   the view itself; this entry does not serve it.
*/
PyObject *kos_transform_new(
    PyTypeObject *type,
    PyObject *args,
    PyObject *kwds,
    const KosTransformSpec *spec);


/**
   A provider's step body: the work of one ki_step after the shared
   entry has admitted it.
*/
typedef KosIterStepResult (*KosTransformStepBody)(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out);


/* The short kind name ("map", "filter") for messages: the class
   __name__, which is the last segment of the type's dotted name. */
static inline const char *transform_kind(PyTypeObject *type) {
  const char *name = type->tp_name;
  const char *dot = strrchr(name, '.');

  return dot ? dot + 1 : name;
}


/**
   The suite's ki_busy: 1 with "KIND is already being iterated" set as
   a ValueError when a step is in flight, else 0, whichever method
   asks. kos_transform_step and the throw refuse a busy transform
   through it.
*/
int kos_transform_busy(PyObject *self, const char *method);


/**
   The ki_step entry every provider steps through: a closed transform
   is exhausted, a busy one refuses, and a non-None send value is a
   TypeError. Otherwise the transform is marked busy and body runs.
   The mark covers the whole step, from entry to a synchronous return
   or, for an installed step (KOS_ITER_INSTALLED or
   KOS_ITER_INSTALLED_VALUE), to ki_finish or the step clear, so a
   source fetch or a plain callable running synchronously in body is
   covered as well.
*/
KOS_OP_INLINE KosIterStepResult kos_transform_step(
    KosContext *ctx,
    PyObject *self,
    PyObject *send_val,
    PyObject **out,
    KosTransformStepBody body) {

  KosTransform *t = (KosTransform *) self;
  KosIterStepResult result;

  if (t->closed) {
    *out = NULL;
    return KOS_ITER_EXHAUSTED;
  }

  if (kos_transform_busy(self, NULL))
    return KOS_ITER_ERROR;

  if (send_val && send_val != Py_None) {
    PyErr_Format(PyExc_TypeError,
                 "can't send a value into a %s; it takes none",
                 transform_kind(Py_TYPE(self)));
    return KOS_ITER_ERROR;
  }

  t->busy = KOS_TF_STEPPING;
  result = body(ctx, self, send_val, out);

  /* an installed step keeps the mark until ki_finish or the step
     clear; every synchronous outcome releases it here */
  if (result != KOS_ITER_INSTALLED && result != KOS_ITER_INSTALLED_VALUE)
    t->busy = KOS_TF_IDLE;

  return result;
}


/**
   A fetch resume's first act: the source's step, deferred or not, is
   over. Only the end of the protocol the source steps ends the fetch
   (kos_iter_request_ended): StopIteration from a sync source,
   StopAsyncIteration from an async one, either from a source of both
   protocols; any other source's other end propagates as any failure
   does. The transform is a provider on the
   sync protocol, whose end is StopIteration, so an async source's end
   is restated as the transform's own here, before the finish and the
   consumer judge it. A provider is finished (ki_finish), exhausted
   when the delivery is its end; a plain iterator needs nothing. The
   transform owns its source, so the finish is its own.

   This is the form for a provider whose step goes on past one
   source's end (chain's live source, cycle, zip-longest, a strict
   zip): it clears the pending StopIteration, and closes itself where
   its own end is reached. Every other delivery goes through
   kos_transform_fetched.

   :return: 1 when the delivery is the source's end, StopIteration
     pending; else 0
*/
static inline int kos_transform_source_fetched(
    KosContext *ctx,
    const KosIterRequest *req,
    PyObject *element) {

  int spent = 0;

  (void) ctx;

  if (! element && PyErr_Occurred()) {
    spent = kos_iter_request_ended(req);
    if (spent && PyErr_ExceptionMatches(PyExc_StopAsyncIteration)) {
      PyErr_Clear();
      PyErr_SetNone(PyExc_StopIteration);
    }
  }
  if (req->islots)
    kos_iter_finish(req->iter, req->islots, spent);
  return spent;
}


/**
   kos_transform_source_fetched for a transform that ends with the
   source: the source's end closes the transform here, as
   KOS_TRANSFORM_FETCH closes it for a source that answered without
   the evaluator. No consumer does it: the end reaches the consumer as
   the step's StopIteration, which a mapped function may also raise,
   so a transform's finish is never told of it (kos_iter_finish).

   :return: 1 when the delivery is the source's end, StopIteration
     pending and the transform closed; else 0
*/
static inline int kos_transform_fetched(
    KosContext *ctx,
    KosTransform *t,
    const KosIterRequest *req,
    PyObject *element) {

  int spent = kos_transform_source_fetched(ctx, req, element);

  if (spent)
    t->closed = 1;
  return spent;
}


/**
   Decline a failed delivery from a transform's resume: the step frame
   is set to return to the transform's cache when the raise walk frees
   it, and the pending exception propagates.
*/
static inline KosOpResult kos_transform_decline(
    KosContext *ctx,
    KosTransform *t) {

  KosNativeFrame_CacheOnFree(ctx, &t->cached_frame);
  return EVAL_RAISE();
}


/**
   Undo a partially installed step before reporting KOS_ITER_ERROR:
   release the held element and pop everything pushed since the step
   began (the program frame, a failed call's prepped frame), so the
   suite contract -- a non-INSTALLED outcome leaves no partial state
   -- holds on every error exit. The step's real exception is fenced
   across the unwind.
*/
KosIterStepResult kos_transform_step_abort(
    KosContext *ctx,
    KosTransform *t,
    KosDynNode *pre_top);


/**
   Install the step's resume-carrying frame (from the cache when
   one is there), push value onto it when one is given, and set resume
   as the frame's resume with the transform as its state. The busy
   mark kos_transform_step set stays on through the install, and the
   install takes the stage's reference (kos_transform_staged). value is
   consumed. label names the frame for the capture-refusal message.
   Returns KOS_ITER_INSTALLED_VALUE, or aborts the step to pre_top and
   returns KOS_ITER_ERROR.
*/
KosIterStepResult kos_transform_stage(
    KosContext *ctx,
    KosTransform *t,
    PyObject *value,
    const KosResumeKind *resume,
    KosDynNode *pre_top);


/**
   Mark the step staged, once per step, taking the stage's reference
   when the frame sits on another context's chain. A frame on the
   transform's own context (a Python adapter's step) takes none: the
   transform holds that context, so the reference would be a cycle
   through it, and the transform dropped mid-await could not be
   finalized until a collection. Without it the frame never outlives
   the transform: the transform's clear frees its context before
   anything else it holds, and a stepper holding the context and the
   transform drops the context first (stepper_release_state).
*/
static inline void kos_transform_staged(KosContext *ctx, KosTransform *t) {

  if (t->busy == KOS_TF_STAGED || t->busy == KOS_TF_STAGED_OWN)
    return;
  if (ctx == t->ctx) {
    t->busy = KOS_TF_STAGED_OWN;
    return;
  }
  t->busy = KOS_TF_STAGED;
  Py_INCREF(t);
}


/**
   KosContext_NextOrDefer with the transform as the frame's state and
   its cache as the frame cache; a frame installed takes the stage's
   reference
*/
KOS_OP_INLINE KosIterRequestStatus kos_transform_next_or_defer(
    KosContext *ctx,
    KosTransform *t,
    const KosIterRequest *req,
    const KosResumeKind *resume,
    PyObject **out) {

  KosIterRequestStatus s = KosContext_NextOrDefer(
      ctx, req, resume, t, &t->cached_frame, out);

  if (s == KOS_IREQ_CONTINUES)
    kos_transform_staged(ctx, t);
  return s;
}


/* === a step in a continuation ===

   A step frame's state is the transform, and what the step holds
   between its resumes is on the transform too: the value in flight,
   the position in a step that fetches more than once, a row being
   filled. A clone of the state would carry none of it, so the step
   kinds have no clone. A continuation holds a step through the kind's
   capture, and the kind's apply puts it on the transform again
   (KosResumeKind). What outlives a step -- how far each source has
   run, closed, a provider's running fields -- is the transform's and
   no part of a capture: a step resumed from one goes on from where
   the sources are. The sources themselves are recorded, by identity:
   a step's resumes finish a source through the transform's request
   for it, so a capture is applied only to a transform that holds the
   sources it held, and one that has moved on, retired one or let go
   of them refuses. A source whose iterable had not been asked for its
   iterator at the capture is recorded as not acquired: no fetch was
   made of it, and it is whichever source the transform holds in that
   position at the apply. */


/**
   A step's capture: what a continuation holds for a step frame in
   place of the transform. Made once and never changed.
*/
typedef struct KosTransformCapture {
  KosResumeCapture head;  /* the step kind that made it */
  PyObject *transform;  /* the transform whose step it is, owned */
  PyObject *sources;    /* a tuple of the transform's source iterators
                           as the step held them, None for a slot
                           that held none and Ellipsis for one not
                           yet acquired, owned */
  PyObject *pending;    /* base.pending as the step held it, owned, or
                           NULL. For a provider whose step fills a
                           row, a tuple of the elements filed so far,
                           the capture's own */
  uint16_t idx;         /* base.idx */
} KosTransformCapture;


/**
   A capture of t's step, made by the step kind kind. pending is
   stolen, and may be NULL.

   :return: a new reference, or NULL with PyErr set
*/
PyObject *kos_transform_capture_new(
    const KosResumeKind *kind,
    KosTransform *t,
    PyObject *pending);


/**
   The first act of a step kind's apply: the transform a capture names,
   with base.idx as the step held it and the transform's step open.
   The step is opened for a frame on ctx's chain, as
   kos_transform_step and kos_transform_stage open one: a transform
   with a step open elsewhere refuses as it refuses a second step,
   and so does one whose sources are not the ones the capture
   recorded. The value in flight is left for the caller to put back.

   :return: the transform, borrowed from the capture, or NULL with the
       refusal set
*/
KosTransform *kos_transform_capture_open(
    KosContext *ctx,
    PyObject *capture);


/* The capture and apply of a step kind whose step holds no more than
   base.pending, by reference, and base.idx. */
PyObject *kos_transform_step_capture(const KosResumeKind *kind, void *state);
void *kos_transform_step_apply(KosContext *ctx, PyObject *capture);

/* The capture and apply of a step kind whose step fills a row of one
   element per source in base.pending, up to base.idx (zip,
   zip-longest): the capture takes the elements filed so far, and each
   apply gives the transform a row of its own holding them. */
PyObject *kos_transform_row_capture(const KosResumeKind *kind, void *state);
void *kos_transform_row_apply(KosContext *ctx, PyObject *capture);


/**
   A row of size slots holding the elements of filed, a tuple, at its
   first positions, the rest empty for the step to fill.

   :return: a new reference, or NULL with PyErr set
*/
PyObject *kos_transform_row_from(PyObject *filed, Py_ssize_t size);


/* A provider step kind. settlep is 1 for a kind taking a call's
   result, settled first, and 0 for one taking its delivery as it is.
   capturep and applyp are the kind's capture and apply. */
#define KOS_TRANSFORM_STEP_KIND_OF(ident, label, fnp, settlep,          \
                                   capturep, applyp)                    \
  static const KosResumeKind ident = {                                  \
    (label), (fnp), kos_transform_step_clear, NULL, NULL, (settlep),    \
    kos_transform_step_traverse, NULL, 0, (capturep), (applyp) }

/* A provider step kind taking its delivery as it is, whose step holds
   no more than base.pending and base.idx. */
#define KOS_TRANSFORM_STEP_KIND_AS_IS(ident, label, fnp)                \
  KOS_TRANSFORM_STEP_KIND_OF(ident, label, fnp, 0,                      \
                             kos_transform_step_capture,                \
                             kos_transform_step_apply)

/* A provider step kind taking a call's result, settled first, whose
   step holds no more than base.pending and base.idx. */
#define KOS_TRANSFORM_STEP_KIND(ident, label, fnp)                      \
  KOS_TRANSFORM_STEP_KIND_OF(ident, label, fnp, 1,                      \
                             kos_transform_step_capture,                \
                             kos_transform_step_apply)

/* A provider step kind taking its delivery as it is, whose step fills
   a row in base.pending up to base.idx. */
#define KOS_TRANSFORM_ROW_STEP_KIND(ident, label, fnp)                  \
  KOS_TRANSFORM_STEP_KIND_OF(ident, label, fnp, 0,                      \
                             kos_transform_row_capture,                 \
                             kos_transform_row_apply)


/**
   The fetch a provider's step makes, with the outcomes every provider
   handles alike: on DELIVERED element is the new reference and the
   step goes on; on EXHAUSTED the provider closes and reports it; on
   CONTINUES the fetch was deferred to resume on an installed frame
   and the step reports its work installed; on ERROR the step aborts
   to pre_top. req is the source's held request, whose kind decides
   the fetch.
*/
#define KOS_TRANSFORM_FETCH(ctx, t, req, resume, pre_top, out, element)  \
  do {                                                                  \
    switch (kos_transform_next_or_defer((ctx), (KosTransform *) (t),  \
                                        (req), (resume), &(element))) { \
      case KOS_IREQ_DELIVERED:                                          \
        break;                                                          \
      case KOS_IREQ_EXHAUSTED:                                          \
        (t)->closed = 1;                                                \
        *(out) = NULL;                                                  \
        return KOS_ITER_EXHAUSTED;                                      \
      case KOS_IREQ_CONTINUES:                                          \
        return KOS_ITER_INSTALLED_VALUE;                                \
      default:                                                          \
        return kos_transform_step_abort((ctx), (t), (pre_top));         \
    }                                                                   \
  } while (0)


/* The suite functions other than ki_step, shared by every provider.

   A closed transform closes no source itself, as Python's map and zip
   close none: kos_transform_close, and kos_transform_throw given
   GeneratorExit, mark it closed and let go of its sources. A source
   nothing else holds is then collected as any dropped iterator is; one
   held elsewhere stays open. */
KosIterStepResult kos_transform_throw(
    KosContext *ctx,
    PyObject *self,
    PyObject *throw_typ,
    PyObject *throw_exc,
    PyObject **out);
int kos_transform_close(PyObject *self);
void kos_transform_finish(PyObject *self, int exhausted);


/**
   The clear of every provider step kind: a step frame torn down with
   its resume still set releases the record's busy mark and the value
   in flight, so the transform can be stepped again, and the stage's
   reference last. Takes the KosTransform the frame's state points at
*/
void kos_transform_step_clear(void *state);

/* The traverse of every provider step kind: the staged reference. */
int kos_transform_step_traverse(void *state, visitproc visit, void *arg);
KosContext *kos_transform_pyctx(PyObject *self);


/* The GC and Python surfaces, shared by every provider. */
int kos_transform_traverse(PyObject *self, visitproc visit, void *arg);
int kos_transform_clear(PyObject *self);
void kos_transform_dealloc(PyObject *self);
PyObject *kos_transform_repr(PyObject *self);

extern PyMethodDef kos_transform_methods[];
extern PyAsyncMethods kos_transform_async_methods;


/* === The providers ===
   Each is its own file under transform/, included into transform.c.
   They declare nothing of their own, so their types are declared
   here. */

extern KosEvaluatedTypeObject KosMapType;
extern KosEvaluatedTypeObject KosFilterType;
extern KosEvaluatedTypeObject KosFilterFalseType;
extern KosEvaluatedTypeObject KosZipType;
extern KosEvaluatedTypeObject KosZipLongestType;
extern KosEvaluatedTypeObject KosChainType;
extern KosEvaluatedTypeObject KosCompressType;
extern KosEvaluatedTypeObject KosCycleType;
extern KosEvaluatedTypeObject KosAccumulateType;
extern KosEvaluatedTypeObject KosBatchedType;
extern KosEvaluatedTypeObject KosDropWhileType;
extern KosEvaluatedTypeObject KosTakeWhileType;
extern KosEvaluatedTypeObject KosStarMapType;
extern KosEvaluatedTypeObject KosISliceType;
extern KosEvaluatedTypeObject KosPairwiseType;
extern KosEvaluatedTypeObject KosDemandIteratorType;


#define KosMap_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosMapType)))

#define KosFilter_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosFilterType)))

#define KosZip_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosZipType)))

#define KosZipLongest_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosZipLongestType)))

#define KosChain_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosChainType)))

#define KosCompress_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosCompressType)))

#define KosCycle_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosCycleType)))

#define KosAccumulate_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosAccumulateType)))

#define KosBatched_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosBatchedType)))

#define KosDropWhile_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosDropWhileType)))

#define KosTakeWhile_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosTakeWhileType)))

#define KosStarMap_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosStarMapType)))

#define KosISlice_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosISliceType)))

#define KosPairwise_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosPairwiseType)))


#define KosDemandIterator_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosDemandIteratorType)))


/**
   A demand iterator over iterable: a sync iterator whose every step,
   send, throw and close reaches its source on the demand path,
   whoever steps it. The source is acquired as a transform's is
   (kos_iter_request_set_source). iterable is borrowed.

   :return: a new reference, or NULL with PyErr set (a TypeError for
     what is not iterable)
*/
PyObject *KosDemandIterator_New(PyObject *iterable);


/**
   Ready every provider and insert it into the module dict.
   KosTransform is a struct rather than a type, so the base has
   nothing to ready ahead of them and the order is free.
*/
int koskari_transform_init(PyObject *mod);
int koskari_transform_clear(PyObject *mod);


#endif /* KOSKARI_TRANSFORM_H */


// The end.
