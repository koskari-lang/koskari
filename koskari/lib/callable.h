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


#ifndef KOSKARI_CALLABLE_H
#define KOSKARI_CALLABLE_H


#include <Python.h>

#include "eval.h"
#include "evaluated.h"


struct KosContext;


/**
   Check-and-resolve in one: when obj is a KosCallable (a KosEvaluated
   whose suite carries the install slot), store the resolved suite into
   *out_slots and return 1; otherwise return 0 with *out_slots
   untouched. The single resolve serves the whole call sequence --
   frame prep and dispatch take the suite from here rather than
   re-resolving.
*/
static inline int KosCallable_CheckSlots(
    PyObject *obj,
    KosCallSlots **out_slots) {

  if (! obj || ! KosEvaluated_Check(obj))
    return 0;

  KosCallSlots *slots = KosEvaluated_CallSlots(Py_TYPE(obj));
  if (! slots->kc_vinstall)
    return 0;

  *out_slots = slots;
  return 1;
}


static inline int kos_callable_check(PyObject *obj) {

  KosCallSlots *slots;
  return KosCallable_CheckSlots(obj, &slots);
}

#define KosCallable_Check(obj) kos_callable_check(obj)


/* === KosCallShape: a callable held for repeated invocation === */

/**
   How a held callable is invoked, resolved once:

   FRAME -- a KosCallable; invoke through the evaluator's call entry,
   whose install reports whether it completed in hand or installed a
   frame. A KosCallable always runs in the running evaluator; routing
   one across the Python boundary would force a fresh context and a
   nested loop for a call the current one can make.
   PLAIN -- an ordinary python callable, needing no evaluator at all;
   invoke directly.
*/
typedef enum KosCallShapeKind {
  KOS_CALL_SHAPE_FRAME = 0,
  KOS_CALL_SHAPE_PLAIN,
} KosCallShapeKind;


/**
   A callable an object holds and invokes repeatedly, with its calling
   shape resolved at construction rather than per call. cs_callable is
   owned -- the holder's traverse visits it and its clear releases it
   through KosCallShape_Clear.
*/
typedef struct KosCallShape {
  PyObject *cs_callable;
  uint8_t cs_kind;
  uint8_t cs_direct;   /* FRAME only: the install fills a frame whose
                          return is the call's value, guaranteed --
                          true for an exact non-yielding KosFunction.
                          Other FRAME shapes (values, bound methods)
                          may complete inline instead, so a caller
                          relying on frame-return delivery must host
                          them under a frame of its own. */
} KosCallShape;


/**
   Resolve callable's shape into *shape, taking a reference.
*/
void KosCallShape_Init(KosCallShape *shape, PyObject *callable);


static inline void KosCallShape_Clear(KosCallShape *shape) {

  Py_CLEAR(shape->cs_callable);
}


/* === KosArgSpread: tuple + dict as a vectorcall vector === */


/**
   A tuple of positionals and a dict of keywords spread into a
   vectorcall-shaped vector: argv holds the positionals then the
   keyword values, kwnames names the keywords (NULL when there are
   none). The spread holds what the callee may otherwise lose under
   it: a reference to each keyword value taken from a dict (the last
   nheld entries of argv) and to a bound tuple, since code the callee
   runs can reach a live keywords dict or a partial's __setstate__
   and drop them before the callee consumes its arguments. Entries
   taken from a call vector stay borrowed: the caller's frame holds
   them. A keyword vector goes in the caller's buffer when it fits,
   else on the heap.
*/
typedef struct {
  PyObject *const *argv;
  Py_ssize_t nargs;
  PyObject *kwnames;
  PyObject **heap;
  Py_ssize_t nheld;
  PyObject *held_tuple;
} KosArgSpread;


/**
   Fill spread from args_tuple (may be NULL) and kwds_dict (may be NULL
   or empty). Without keywords argv borrows the tuple's item array and
   nothing is used or allocated. With keywords the vector goes in buf
   when nargs plus the keyword count fits bufcap, else on the heap; buf
   may be NULL with bufcap 0, and the keyword values are held. A dict
   subclass is read as its type reads it, through a plain copy.
   Returns 0, or -1 with PyErr set and nothing left to clear.
*/
int KosArgSpread_Init(
    KosArgSpread *spread,
    PyObject *args_tuple,
    PyObject *kwds_dict,
    PyObject **buf,
    Py_ssize_t bufcap);


/**
   Fill spread with a bound tuple of positionals and a bound dict of
   keywords (either may be NULL or empty) merged with a call vector
   (args, nargs, kwnames): bound positionals first, then the call's,
   then the keyword values. A call keyword that names a bound keyword
   replaces its value in place. With nothing bound argv borrows args
   itself and nothing is allocated. Otherwise the vector goes in buf
   when it fits bufcap, else on the heap; buf may be NULL with bufcap
   0. The bound tuple and the keyword values taken from the bound dict
   are held; entries from the call vector are borrowed from it. Names
   are matched by their text, so no Python code runs
   inside the merge. A bound key that is not a str raises TypeError,
   and so does a call name when there are bound keywords to match it
   against. Returns 0, or -1 with PyErr set and nothing left to clear.
*/
int KosArgSpread_InitMerged(
    KosArgSpread *spread,
    PyObject *bound_args,
    PyObject *bound_kwds,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    PyObject **buf,
    Py_ssize_t bufcap);


/** Release what KosArgSpread_Init or KosArgSpread_InitMerged took. */
void KosArgSpread_Clear(KosArgSpread *spread);


/**
   The keyword dict src as PyDict_Next and PyObject_Call may read it.
   Both read the dict storage raw, so a dict subclass that relays its
   reads, such as a module namespace, is copied into a plain dict
   first. src is borrowed. Returns src, borrowed, with *owned NULL; or
   the copy, which *owned holds for the caller to release; or NULL with
   PyErr set.
*/
PyObject *KosKeywords_Plain(PyObject *src, PyObject **owned);


/**
   Merge the **: operand src into dst, a later key replacing an earlier
   one. An operand with no keys method is refused by its type, as no
   mapping, so that an error raised while reading it reaches the caller
   as itself. Keys of any type pass. Returns 0, or -1 with PyErr set.
*/
int KosKeywords_Merge(PyObject *dst, PyObject *src);


/**
   Copy src's items into dst under exact str keys: a str subclass key
   is stored as a plain str, and any other key raises TypeError. The
   bound keywords of partial and values go through it, so the merge
   can match names by text. src may be NULL. Returns 0, or -1 with
   PyErr set.
*/
int KosKeywords_Update(PyObject *dst, PyObject *src);


/* === Python-slot adapters === */

/**
   Invoke a callable from Python through the kos call interface: resolve
   the call suite and dispatch its kc_pycall worker; PyObject_Call is the
   fallback for anything without one. The result is whatever the type's
   surface dictates -- a Coroutine or AsyncGenerator for async-surface
   types, a completed value for demand-surface types.

   callable, args, kwds are borrowed. args may be NULL.
*/
PyObject *Koskari_AsyncCall(
    PyObject *callable, PyObject *args, PyObject *kwds);

/**
   tp_call filler for an async-surface callable: Koskari_AsyncCall.
*/
PyObject *KosCallAdapt_CallAsync(
    PyObject *self, PyObject *args, PyObject *kwds);


/* === KosNativeFunction: a KosCallable over a static definition === */


struct KosResumeKind;


/**
   The static definition of a native function, written the way a
   PyMethodDef is: a table of them is made into objects at a unit's
   init (KosNative_AddFunctions, KosNative_AddMethods).

   install is the call suite's install (evaluated.h) and the whole of
   the callable: it puts the call's work on the running evaluator and
   answers what it did. It is handed the native function object as its
   callable, and reads its definition through KosNative_DEF.

   A native whose body is a chain of resumes names its first resume in
   resume and takes KosNative_InstallResume as its install
   (KOS_NATIVE_RESUME). A native that does its own work to reach
   another callable, or completes in hand, supplies an install of its
   own (KOS_NATIVE_INSTALL). One that prepares what its resume is
   delivered names both (KOS_NATIVE_DEF) and starts the resume itself
   (KosNative_StartResume).

   min_args and max_args are the positional bounds, receiver included,
   that KosNative_CheckArgs applies, and it refuses every keyword.
   They are for an install or a Python call that serves several
   definitions, as KosNative_InstallResume does, and so has no shape
   of its own to state. An install written for one native states its
   shape where it reads its arguments (KosArgs_Parse, args.h), names
   included, and makes no use of the check.

   pycall is the call made from Python. NULL takes the one every
   KosCallable can share: the install is run on a new context under
   demand and its result returned. A definition names its own when
   its Python call is not its install evaluated, as one that hands
   back what its target returns unevaluated or reads the calling
   context, or when it has a shorter way to the same answer.
*/
typedef struct KosNativeDef {
  const char *name;
  const char *doc;
  KosVectorInstallFunc install;
  const struct KosResumeKind *resume;
  uint8_t min_args;
  uint8_t max_args;
  vectorcallfunc pycall;
} KosNativeDef;


#define KOS_NATIVE_DEF(name, install, resume, min_args, max_args, pycall, \
                       doc)                                             \
  { (name), (doc), (install), (resume), (min_args), (max_args), (pycall) }

#define KOS_NATIVE_INSTALL(name, install, min_args, max_args, pycall, doc) \
  KOS_NATIVE_DEF(name, install, NULL, min_args, max_args, pycall, doc)

#define KOS_NATIVE_RESUME(name, resume, min_args, max_args, doc)        \
  KOS_NATIVE_DEF(name, KosNative_InstallResume, resume, min_args,       \
                 max_args, NULL, doc)


/** The definition a native function was made from. */
const KosNativeDef *KosNative_DEF(PyObject *callable);


/** The native's name, borrowed. */
PyObject *KosNative_Name(PyObject *callable);


/** The type a native method was added to, NULL for a function. */
PyTypeObject *KosNative_Owner(PyObject *callable);


/**
   Is obj a native method: a native function that takes its receiver
   first and binds one when read through an instance?
*/
int KosNativeMethod_Check(PyObject *obj);


/**
   Check a native's call against its definition: no keywords, and a
   positional count within min_args and max_args. For an install or a
   Python call shared between definitions; one that parses its own
   arguments does not call it. Returns 0, or -1 with TypeError set.
*/
int KosNative_CheckArgs(
    PyObject *callable,
    Py_ssize_t nargs,
    PyObject *kwnames);


/**
   Put a native frame on the evaluator with resume as its resume and
   state as the resume's owned state, and answer RESUME with value:
   the caller's relay tail-calls resume with it, and the frame's
   return is the call's result. A tail call's frame is the caller's
   own, reset. state is borrowed and a reference taken; value is
   consumed, and may be NULL to deliver nothing.
*/
KosOpResult KosNative_StartResume(
    KosContext *ctx,
    const struct KosResumeKind *resume,
    PyObject *state,
    PyObject *value,
    int tail_call);


/**
   The install of a native whose body is a chain of resumes: the
   arguments are checked, the first becomes the state of the
   definition's resume, and the second, when the call carries one, is
   delivered to it (KosNative_StartResume).
*/
KosOpResult KosNative_InstallResume(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call);


/**
   Make a native function of each definition up to the row with no
   name and set it on mod, under its name with each "-" as "_".
   Returns 0, or -1 with the error set.
*/
int KosNative_AddFunctions(PyObject *mod, const KosNativeDef *defs);


/**
   A tp_methods entry that reserves name in a static type's dict for
   KosNative_AddMethods. PyType_Ready sizes the dict's storage for the
   names in the table, so the store that replaces the entry allocates
   nothing that would outlive the module. The function behind the
   entry is never the method: it refuses the call.
*/
#define KOS_NATIVE_RESERVE(name)                                        \
  { (name), (PyCFunction) (void (*)(void)) KosNative_Reserved,          \
    METH_VARARGS | METH_KEYWORDS, NULL }

PyObject *KosNative_Reserved(PyObject *self, PyObject *args, PyObject *kwds);


/**
   Make a native method of each definition up to the row with no name
   and store it in owner's dict under its name, which the type's methods
   table reserved (KOS_NATIVE_RESERVE) or a slot of the type defined.
   owner is a ready static type; a call's first argument is the
   receiver and is checked against it before the install runs. Returns
   0, or -1 with the error set.
*/
int KosNative_AddMethods(PyTypeObject *owner, const KosNativeDef *defs);


/**
   Release what KosNative_AddMethods stored in owner's dict, leaving
   None under each name. A static type's dict outlives the module, so
   the unit that added the methods removes them at its clear. Returns
   0, or -1 with the error set.
*/
int KosNative_RemoveMethods(PyTypeObject *owner, const KosNativeDef *defs);


int koskari_callable_init(PyObject *mod);
int koskari_callable_clear(PyObject *mod);


#endif


// The end.
