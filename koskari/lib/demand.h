/*
  This library is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 3 of the License, or
  (at your option) any later version.

  This library is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this library; if not, see <http://www.gnu.org/licenses/>.
*/


#ifndef KOSKARI_DEMAND_H
#define KOSKARI_DEMAND_H


#include <Python.h>

#include "callable.h"


extern KosEvaluatedTypeObject KosDemandCallableType;


/**
   The layout of Demand and its subtype (Procedure).
   vectorcall is the per-type Python vectorcall entry, taken from the
   type's kc_pyvectorcall at construction; the types are method
   descriptors, so CPython calls them unbound with self prepended.
*/
typedef struct {
  PyObject_HEAD
  PyObject *wrapped;
  vectorcallfunc vectorcall;
  KosDynFrame *cached_frame; /* the inert code-less root frame boundary
                               calls reuse; NULL until the first one
                               returns it, and emptied while a call
                               runs */
  uint8_t generator;         /* wrapped is a generator function: a call
                               runs none of its body, and its ready
                               frame becomes the sync generator
                               (KosGen_NewFromFrame) */
} KosDemandObject;

#define KosDemand_VECTORCALL_OFFSET offsetof(KosDemandObject, vectorcall)


#define KosDemand_CheckExact(obj) \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosDemandCallableType)))

#define KosDemand_Check(obj) \
  ((obj) && PyObject_TypeCheck((obj), KOS_EVALUATED_PYTYPE(KosDemandCallableType)))


/**
   Is callable a generator function, whose call makes a generator and
   evaluates none of its body? A demand call of one, through a Demand,
   demand-call or demand-apply, makes the sync generator.
*/
int KosDemand_WrapsGenerator(PyObject *callable);


/**
   The conversion demand-iter makes. Returned as it is: a demand
   generator, a demand iterator, a sync iterator that is no provider.
   Wrapped in a demand iterator (KosDemandIterator_New): any other
   KosIter provider, and anything with __anext__. What is left is no
   iterator: with strict the demand iterator acquires it as an
   iterable, a TypeError when it is not one; without, it is returned
   as it is. value is consumed.

   :return: a new reference, or NULL with PyErr set
*/
PyObject *KosDemand_ConvertIterator(PyObject *value, int strict);


/**
   Return the inner callable held by a Demand instance.

   obj must be a Demand. Returns a borrowed reference.
*/
PyObject *KosDemand_GetWrapped(PyObject *obj);


/**
   Create a new Demand wrapping the given callable. Returns a new reference.
   Idempotent: if wrapped is already a Demand, the same object is returned.

   wrapped is borrowed. Caller retains ownership.
*/
PyObject *KosDemand_New(PyObject *wrapped);


int koskari_demand_init(PyObject *mod);
int koskari_demand_clear(PyObject *mod);

/**
   Run callable on the demand path from the Python boundary and return
   its finished result: a KosCallable runs to completion on a fresh
   context with suspension denied; a plain Python callable is called
   and an awaitable result stepped, and denied if it suspends. args
   (may be NULL) and kwargs (may be NULL) are borrowed. Returns a new
   reference, or NULL with PyErr set.
*/
PyObject *Koskari_DemandSync(PyObject *callable, PyObject *args, PyObject *kwargs);


/**
   Koskari_DemandSync over a vector: nargs positionals in args, then
   one value per kwnames entry (may be NULL). All borrowed.
*/
PyObject *Koskari_DemandSyncVector(
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames);


/**
   A Demand wrapper, or a subtype, called from Python: the demand core
   over the vector on the wrapped callable, driving the context the
   wrapper caches. args holds nargsf positionals (vectorcall-encoded)
   then one value per kwnames entry. New reference, or NULL with PyErr
   set; TypeError when the wrapper holds nothing.
*/
PyObject *KosDemand_CallVector(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames);


/**
   Set KoskariSyncViolation on PyErr with msg as the message string.

   Called from guard sites (eval_event_await among them) to raise the
   violation as an in-eval exception without duplicating exception
   registration.
*/
void kos_demand_set_sync_violation(const char *msg);


/**
   A KoskariSyncViolation instance with msg, the exception a refused
   await has thrown into it. New reference, or NULL with PyErr set.
*/
PyObject *kos_demand_new_sync_violation(const char *msg);


/**
   Refuse an await that stays suspended after the violation was thrown
   into it (every refusal throws first, so the awaitable may answer
   with a value or its own error): the
   await iterator, what the awaitable's __await__ returned (for a Koskari
   coroutine, an iterator forwarding to it), is closed through its close(), so
   what was started is finished as if it had run and failed
   asynchronously, and KoskariSyncViolation with msg is set. An error
   the close raises is set in its place, with the violation as its
   context. await_iter is stolen and may be NULL (nothing to close).
*/
void kos_demand_refuse_suspended(PyObject *await_iter, const char *msg);


/**
   Whether the exception set is a KoskariSyncViolation, the refusal of
   a suspension. A boundary that cannot suspend reads its drive's
   failure with this.

   :return: 1 when one is set, 0 for any other exception or none
*/
int kos_demand_sync_violation_set(void);


#endif /* KOSKARI_DEMAND_H */


// The end.
