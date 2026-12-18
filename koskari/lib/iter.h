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


#ifndef KOSKARI_ITER_H
#define KOSKARI_ITER_H


#include <Python.h>

#include "evaluated.h"


/* === KosPyAsyncGen === */


/**
   KosPyAsyncGen wraps a KosContext for Python's async generator protocol.

   Similar to KosCoroutine but yields values via __anext__. A KosIter
   provider: its kos_iter suite steps by splicing the generator's frames
   onto the consumer context (KOS_ITER_INSTALLED), with delivery to the
   consumer frame's resume.
*/

extern KosEvaluatedTypeObject KosPyAsyncGenType;


/**
   The sync generator: a KosPyAsyncGen by layout and by its kos_iter
   suite, so the evaluator steps the two alike, with a python
   generator's protocol in place of the async one. What a demand
   function that is a generator function returns. Its frame takes
   the inherited demand mark at every entry, whoever steps it
   (KosGenState.demand), so a suspension in its body is refused; and
   it reads no async generator hooks, so one dropped unfinished is
   closed where it is dropped, as a python generator is.
*/
extern KosEvaluatedTypeObject KosPyGenType;


struct KosPyAsyncGen {
  PyObject_HEAD
  KosContext *ctx;
  /* the generator's state between installs: the resting span and
     what the next install needs; a GEN node marks the span on a chain
     while it is installed and refers back here */
  KosGenState state;
  PyObject *code_name;  /* strong ref; KosCode name for repr (ctx may not expose frame) */
  /* the function that made the call, owned for the generator's whole
     life so the dealloc can store the finished generator on it
     (KosFunction_DEAD_RECORD); NULL otherwise */
  PyObject *fn;
  /* the thread's async generator finalizer hook, taken when the hooks
     were initialised (PEP 525); the finalizer calls it in place of the
     synchronous close. NULL when none was set, or once it was called */
  PyObject *finalizer;
  PyObject *weakreflist;
  uint8_t closed;        /* generator closed */
  /* the PEP 525 hooks were read, on the first method call or drive */
  uint8_t hooks_inited;
};


#define KosPyAsyncGen_Check(obj)                                        \
  ((obj) && PyType_IsSubtype((obj)->ob_type,                            \
                             KOS_EVALUATED_PYTYPE(KosPyAsyncGenType)))

#define KosPyAsyncGen_CheckExact(obj)                                   \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosPyAsyncGenType)))

#define KosPyGen_CheckExact(obj)                                        \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosPyGenType)))


/**
   What an error message calls the iterator it is about: a sync
   generator goes by a python generator's name, and any other provider
   by an async one's
*/
static inline const char *kos_gen_kind_name(PyObject *iter) {
  return KosPyGen_CheckExact(iter) ? "generator" : "async generator";
}


/**
   A wrapper over an unstarted generator's frame, complete before it is
   GC-tracked: the state is what the traverse reads, so it is filled
   here rather than by the caller afterwards. Steals ctx (may be NULL)
   and frame (freed on failure). fn (borrowed, may be NULL) is the
   function that made the call: its stored dead generator is the record
   revived when one of this type is waiting, else a fresh allocation.
   type is KosPyAsyncGenType or KosPyGenType.
*/
PyObject *KosPyAsyncGen_New(
    PyTypeObject *type,
    KosContext *ctx,
    KosDynFrame *frame,
    PyObject *fn);


/**
   Close and free the resting span and the context owned by an async
   generator without freeing the Python wrapper. Safe when other
   references may remain alive
*/

void KosPyAsyncGen_Teardown(KosPyAsyncGen *agen);


/**
   Create a KosPyAsyncGen from code and namespace. Requires KosCode_YIELDS(code).
   Caller owns the returned reference.

   :param code: KosCode with yield opcodes
   :param ns: frame namespace (new ref consumed)
   :return: new KosPyAsyncGen or NULL on error
*/
PyObject *KosAsyncGen_NewFromCodeAndNs(KosCode *code, PyObject *ns);

/**
   An AsyncGenerator over a ready root frame (stolen; freed on
   failure): the frame is the resting span, its fn tag kept so the
   frame returns to the function's cache when the generator is
   exhausted. The one constructor a function call uses,
   from either boundary; fn is that function (borrowed, NULL for an
   Expression) and holds the record between calls.
*/
PyObject *KosAsyncGen_NewFromFrame(PyObject *fn, KosDynFrame *frame);

/**
   The sync generator (KosPyGenType) over a ready root frame, as
   KosAsyncGen_NewFromFrame makes the async one: the last step of a
   demand function's call of a generator function.
*/
PyObject *KosGen_NewFromFrame(PyObject *fn, KosDynFrame *frame);


/* === Unit lifecycle === */


int koskari_iter_init(PyObject *mod);
int koskari_iter_clear(PyObject *mod);


#endif


// The end.
