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
   koskari/lib/callable.c

   The call suite's shared pieces: the tuple-and-dict argument spread
   and the reusable Python-slot adapters over a KosEvaluatedTypeObject's
   kos_call suite.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


#include "lib.h"


/* === KosCallShape === */


void KosCallShape_Init(KosCallShape *shape, PyObject *callable) {

  Py_INCREF(callable);
  shape->cs_callable = callable;
  shape->cs_kind = KosCallable_Check(callable)
      ? KOS_CALL_SHAPE_FRAME : KOS_CALL_SHAPE_PLAIN;

  /* The frame-return guarantee needs the callable to actually take a
     frame, not merely to be a KosCallable: a yielding KosFunction's
     install completes in hand with a new AsyncGenerator, so its return
     is never the call's value. */
  shape->cs_direct =
      (Py_TYPE(callable) == KOS_EVALUATED_PYTYPE(KosFunctionType)
       && KosFunction_CODE(callable)
       && ! KosCode_YIELDS((KosCode *) KosFunction_CODE(callable)));
}


/* === KosArgSpread === */


PyObject *KosKeywords_Plain(PyObject *src, PyObject **owned) {

  *owned = NULL;
  if (likely(PyDict_CheckExact(src)))
    return src;

  *owned = PyDict_New();
  if (! *owned || PyDict_Update(*owned, src) < 0) {
    Py_CLEAR(*owned);
    return NULL;
  }
  return *owned;
}


int KosArgSpread_Init(
    KosArgSpread *spread,
    PyObject *args_tuple,
    PyObject *kwds_dict,
    PyObject **buf,
    Py_ssize_t bufcap) {

  Py_ssize_t nargs = args_tuple ? PyTuple_GET_SIZE(args_tuple) : 0;
  Py_ssize_t nkw;
  PyObject **argv = buf;
  PyObject *plain = NULL;

  spread->nargs = nargs;
  spread->kwnames = NULL;
  spread->heap = NULL;
  spread->nheld = 0;
  spread->held_tuple = NULL;

  if (kwds_dict) {
    kwds_dict = KosKeywords_Plain(kwds_dict, &plain);
    if (! kwds_dict)
      return -1;
  }
  nkw = kwds_dict ? PyDict_Size(kwds_dict) : 0;

  /* No keywords: the tuple's item array IS the vector. */
  if (! nkw) {
    Py_XDECREF(plain);
    spread->argv = nargs ? &PyTuple_GET_ITEM(args_tuple, 0) : NULL;
    return 0;
  }

  /* Keywords: extend the vector with the dict's values and name them
     through a kwnames tuple. */
  if (nargs + nkw > bufcap) {
    argv = PyMem_Malloc((size_t) (nargs + nkw) * sizeof(PyObject *));
    if (! argv) {
      Py_XDECREF(plain);
      PyErr_NoMemory();
      return -1;
    }
    spread->heap = argv;
  }

  spread->kwnames = PyTuple_New(nkw);
  if (! spread->kwnames) {
    Py_XDECREF(plain);
    PyMem_Free(spread->heap);
    spread->heap = NULL;
    return -1;
  }

  for (Py_ssize_t i = 0; i < nargs; i++)
    argv[i] = PyTuple_GET_ITEM(args_tuple, i);
  {
    PyObject *k, *v;
    Py_ssize_t pos = 0, i = 0;
    while (PyDict_Next(kwds_dict, &pos, &k, &v)) {
      Py_INCREF(k);
      PyTuple_SET_ITEM(spread->kwnames, i, k);
      Py_INCREF(v);
      argv[nargs + i] = v;
      i++;
    }
    spread->nheld = i;
  }

  /* the names and the values are held; a copy has done its part */
  Py_XDECREF(plain);
  spread->argv = argv;
  return 0;
}


int KosArgSpread_InitMerged(
    KosArgSpread *spread,
    PyObject *bound_args,
    PyObject *bound_kwds,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    PyObject **buf,
    Py_ssize_t bufcap) {

  Py_ssize_t nb = bound_args ? PyTuple_GET_SIZE(bound_args) : 0;
  Py_ssize_t nbk = bound_kwds ? PyDict_Size(bound_kwds) : 0;
  Py_ssize_t nck = kwnames ? PyTuple_GET_SIZE(kwnames) : 0;
  Py_ssize_t npos = nb + nargs;
  Py_ssize_t nkw = nck;
  PyObject **argv = buf;
  PyObject *names = NULL;

  spread->nargs = npos;
  spread->kwnames = NULL;
  spread->heap = NULL;
  spread->nheld = 0;
  spread->held_tuple = NULL;

  /* Nothing bound: the call vector IS the vector. */
  if (! nb && ! nbk) {
    spread->argv = args;
    if (nck) {
      Py_INCREF(kwnames);
      spread->kwnames = kwnames;
    }
    return 0;
  }

  /* Bound keywords: count the call keywords that replace one, so the
     merged names tuple is sized once. Names match by text. */
  if (nbk) {
    Py_ssize_t nhit = 0;

    for (Py_ssize_t j = 0; j < nck; j++) {
      PyObject *k = PyTuple_GET_ITEM(kwnames, j);
      PyObject *bk, *bv;
      Py_ssize_t pos = 0;

      if (! PyUnicode_Check(k))
        goto not_str;
      while (PyDict_Next(bound_kwds, &pos, &bk, &bv)) {
        if (PyUnicode_Check(bk) && PyUnicode_Compare(bk, k) == 0) {
          nhit++;
          break;
        }
      }
    }
    nkw = nbk + nck - nhit;
  }

  if (npos + nkw > bufcap) {
    argv = PyMem_Malloc((size_t) (npos + nkw) * sizeof(PyObject *));
    if (! argv) {
      PyErr_NoMemory();
      return -1;
    }
    spread->heap = argv;
  }

  if (nb) {
    Py_INCREF(bound_args);
    spread->held_tuple = bound_args;
  }
  for (Py_ssize_t i = 0; i < nb; i++)
    argv[i] = PyTuple_GET_ITEM(bound_args, i);
  for (Py_ssize_t i = 0; i < nargs; i++)
    argv[nb + i] = args[i];

  /* Only the call side names keywords: its kwnames serve as they are. */
  if (! nbk) {
    for (Py_ssize_t i = 0; i < nck; i++)
      argv[npos + i] = args[nargs + i];
    if (nck) {
      Py_INCREF(kwnames);
      spread->kwnames = kwnames;
    }
    spread->argv = argv;
    return 0;
  }

  /* The bound keywords head the names, in dict order; a call keyword
     that names one replaces its value there, the rest append. Every
     keyword value is held, the replaced bound one released, so the
     tail of nkw entries is one span to release. */
  names = PyTuple_New(nkw);
  if (! names)
    goto fail;

  {
    PyObject *k, *v;
    Py_ssize_t pos = 0, i = 0;
    Py_ssize_t tail = nbk;

    /* nheld is published with each value stored, so a later key that
       fails the str check releases every value already held */
    while (PyDict_Next(bound_kwds, &pos, &k, &v)) {
      if (! PyUnicode_Check(k))
        goto not_str;
      Py_INCREF(k);
      PyTuple_SET_ITEM(names, i, k);
      Py_INCREF(v);
      argv[npos + i] = v;
      spread->nheld = ++i;
    }

    for (Py_ssize_t j = 0; j < nck; j++) {
      Py_ssize_t at = -1;

      k = PyTuple_GET_ITEM(kwnames, j);
      v = args[nargs + j];
      for (Py_ssize_t h = 0; h < nbk; h++) {
        if (PyUnicode_Compare(PyTuple_GET_ITEM(names, h), k) == 0) {
          at = h;
          break;
        }
      }
      Py_INCREF(v);
      if (at >= 0) {
        Py_SETREF(argv[npos + at], v);
        continue;
      }
      Py_INCREF(k);
      PyTuple_SET_ITEM(names, tail, k);
      argv[npos + tail] = v;
      tail++;
      spread->nheld = tail;
    }
  }

  spread->kwnames = names;
  spread->argv = argv;
  return 0;

 not_str:
  PyErr_SetString(PyExc_TypeError, "keywords must be strings");
 fail:
  Py_XDECREF(names);
  for (Py_ssize_t i = 0; i < spread->nheld; i++)
    Py_DECREF(argv[npos + i]);
  Py_CLEAR(spread->held_tuple);
  PyMem_Free(spread->heap);
  spread->heap = NULL;
  return -1;
}


void KosArgSpread_Clear(KosArgSpread *spread) {

  for (Py_ssize_t i = 0; i < spread->nheld; i++)
    Py_DECREF(spread->argv[spread->nargs + i]);
  spread->nheld = 0;
  Py_CLEAR(spread->held_tuple);
  Py_CLEAR(spread->kwnames);
  PyMem_Free(spread->heap);
  spread->heap = NULL;
  spread->argv = NULL;
}


int KosKeywords_Merge(PyObject *dst, PyObject *src) {

  if (! PyDict_Check(src)) {
    PyObject *keys = PyObject_GetAttrString(src, "keys");

    if (! keys) {
      if (PyErr_ExceptionMatches(PyExc_AttributeError))
        PyErr_Format(PyExc_TypeError,
                     "argument after **: must be a mapping, not %.100s",
                     Py_TYPE(src)->tp_name);
      return -1;
    }
    Py_DECREF(keys);
  }

  return PyDict_Merge(dst, src, 1);
}


int KosKeywords_Update(PyObject *dst, PyObject *src) {

  PyObject *k, *v;
  Py_ssize_t pos = 0;
  PyObject *plain_src;

  if (! src)
    return 0;

  src = KosKeywords_Plain(src, &plain_src);
  if (! src)
    return -1;

  int rc = 0;
  while (PyDict_Next(src, &pos, &k, &v)) {
    if (! PyUnicode_Check(k)) {
      PyErr_SetString(PyExc_TypeError, "keywords must be strings");
      rc = -1;
      break;
    }
    if (PyUnicode_CheckExact(k)) {
      rc = PyDict_SetItem(dst, k, v);
    } else {
      PyObject *plain = PyUnicode_FromObject(k);
      if (! plain) {
        rc = -1;
        break;
      }
      rc = PyDict_SetItem(dst, plain, v);
      Py_DECREF(plain);
    }
    if (rc < 0)
      break;
  }

  Py_XDECREF(plain_src);
  return rc;
}


/* === Python-slot adapters === */


PyObject *Koskari_AsyncCall(
    PyObject *callable,
    PyObject *args,
    PyObject *kwds) {

  /* The kos call interface: the type's Python-boundary worker. */
  if (KosEvaluated_Check(callable)) {
    KosCallSlots *slots = KosEvaluated_CallSlots(Py_TYPE(callable));
    if (slots && slots->kc_pycall)
      return slots->kc_pycall(callable, args, kwds);
  }

  /* No suite worker: the callable speaks for itself. */
  {
    PyObject *empty = NULL;
    if (! args) {
      empty = PyTuple_New(0);
      if (! empty)
        return NULL;
      args = empty;
    }
    PyObject *result = PyObject_Call(callable, args, kwds);
    Py_XDECREF(empty);
    return result;
  }
}


PyObject *KosCallAdapt_CallAsync(
    PyObject *self,
    PyObject *args,
    PyObject *kwds) {

  return Koskari_AsyncCall(self, args, kwds);
}


/* === Override suites === */


/**
   KOS install: a heap subclass overriding __call__ with a KosCallable
   runs it in the calling evaluator, as the instance-call arm of the
   call dispatch does: a callable that binds its receiver gets the
   instance injected as its first positional, a non-descriptor is
   called without it (kos_instance_call_target). A __call__ that is no
   longer a KosCallable is called through tp_call, the value reported
   in hand.
*/
static KosOpResult kos_call_override_kos_vinstall(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  int binds;
  PyObject *target = kos_instance_call_target(callable, &binds);

  if (! target) {
    PyObject *r = PyObject_Vectorcall(callable, args, (size_t) nargs,
                                      kwnames);
    return r ? EVAL_RETURN(r) : EVAL_RAISE();
  }
  if (binds)
    return KosContext_CallMethod(ctx, target, callable, args, nargs,
                                 kwnames, tail_call, NULL, NULL);
  return KosContext_Call(ctx, target, args, nargs, kwnames, tail_call,
                         NULL, NULL);
}


/* KOS carries the install above. PY is empty: no install, so the
   instance is a plain Python callable to every consumer. */
KosCallSlots kos_call_override_suites[2] = {
  { .kc_vinstall = kos_call_override_kos_vinstall },
  { 0 },
};


/* === KosNativeFunction === */


typedef struct {
  PyObject_HEAD
  vectorcallfunc vectorcall;
  const KosNativeDef *def;       /* static: outlives the object */
  PyObject *name;                /* interned str */
  PyTypeObject *owner;           /* borrowed: a static type; NULL for
                                    a function */
} KosNativeFunction;


static KosEvaluatedTypeObject KosNativeFunctionType;
static KosEvaluatedTypeObject KosNativeMethodType;


int KosNativeMethod_Check(PyObject *obj) {
  return obj && Py_TYPE(obj) == KOS_EVALUATED_PYTYPE(KosNativeMethodType);
}


const KosNativeDef *KosNative_DEF(PyObject *callable) {
  return ((KosNativeFunction *) callable)->def;
}


PyObject *KosNative_Name(PyObject *callable) {
  return ((KosNativeFunction *) callable)->name;
}


PyTypeObject *KosNative_Owner(PyObject *callable) {
  return ((KosNativeFunction *) callable)->owner;
}


/* The name a refusal gives the callable: a method's with its type. */
static PyObject *native_display(KosNativeFunction *nf) {

  if (! nf->owner)
    return Py_NewRef(nf->name);
  return PyUnicode_FromFormat("%s.%U", nf->owner->tp_name, nf->name);
}


/* The count a native takes after its first argument, in words. */
static PyObject *native_takes(Py_ssize_t lo, Py_ssize_t hi) {

  if (! hi)
    return PyUnicode_FromString("no arguments");
  if (lo == hi)
    return PyUnicode_FromFormat("exactly %zd argument%s", hi,
                                hi == 1 ? "" : "s");
  if (! lo)
    return PyUnicode_FromFormat("at most %zd argument%s", hi,
                                hi == 1 ? "" : "s");
  return PyUnicode_FromFormat("from %zd to %zd arguments", lo, hi);
}


int KosNative_CheckArgs(
    PyObject *callable,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  KosNativeFunction *nf = (KosNativeFunction *) callable;
  const KosNativeDef *def = nf->def;
  PyObject *display, *takes;

  if (kwnames && PyTuple_GET_SIZE(kwnames)) {
    PyErr_Format(PyExc_TypeError, "%U() takes no keyword arguments",
                 nf->name);
    return -1;
  }
  if (nargs >= def->min_args && nargs <= def->max_args)
    return 0;

  /* a method's receiver, and the first argument of a function that
     takes one, are not counted in what the refusal says */
  if (! def->min_args) {
    takes = native_takes(0, def->max_args);
    if (takes) {
      PyErr_Format(PyExc_TypeError, "%U() takes %U (%zd given)", nf->name,
                   takes, nargs);
      Py_DECREF(takes);
    }
    return -1;
  }
  if (! nargs) {
    PyErr_Format(PyExc_TypeError, "%U() needs an argument", nf->name);
    return -1;
  }

  display = native_display(nf);
  takes = native_takes(def->min_args - 1, def->max_args - 1);
  if (display && takes)
    PyErr_Format(PyExc_TypeError, "%U() takes %U%s (%zd given)", display,
                 takes, nf->owner ? "" : " after its first", nargs - 1);
  Py_XDECREF(display);
  Py_XDECREF(takes);
  return -1;
}


KosOpResult KosNative_StartResume(
    KosContext *ctx,
    const KosResumeKind *resume,
    PyObject *state,
    PyObject *value,
    int tail_call) {

  /* the reference is taken before the install: a tail call resets the
     frame the state was borrowed from */
  Py_INCREF(state);
  if (! KosContext_InstallNativeFrame(ctx, resume, state, 0, NULL,
                                      tail_call)) {
    Py_DECREF(state);
    Py_XDECREF(value);
    return EVAL_RAISE();
  }
  return EVAL_RESUME(value);
}


KosOpResult KosNative_InstallResume(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  if (KosNative_CheckArgs(callable, nargs, kwnames) < 0)
    return EVAL_RAISE();

  return KosNative_StartResume(ctx, KosNative_DEF(callable)->resume, args[0],
                               (nargs > 1) ? Py_NewRef(args[1]) : NULL,
                               tail_call);
}


/* The call suite's install of a native function: its definition's. */
static KosOpResult kos_vinstall_native_function(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  return ((KosNativeFunction *) callable)->def->install(
      ctx, callable, args, nargs, kwnames, tail_call);
}


/* A native method's: the receiver is checked against the owner
   first, as CPython's method descriptor checks it. */
static KosOpResult kos_vinstall_native_method(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  KosNativeFunction *nf = (KosNativeFunction *) callable;

  if (nargs > 0 && ! PyObject_TypeCheck(args[0], nf->owner)) {
    PyErr_Format(PyExc_TypeError,
                 "descriptor \"%U\" for \"%s\" objects does not apply to"
                 " a \"%s\" object",
                 nf->name, nf->owner->tp_name, Py_TYPE(args[0])->tp_name);
    return EVAL_RAISE();
  }
  return nf->def->install(ctx, callable, args, nargs, kwnames, tail_call);
}


/* The call from Python a definition without one of its own takes: the
   install evaluated on a new context under demand. */
static PyObject *native_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  if (kwnames && ! PyTuple_GET_SIZE(kwnames))
    kwnames = NULL;
  return Koskari_DemandSyncVector(self, args, PyVectorcall_NARGS(nargsf),
                                  kwnames);
}


static void native_dealloc(PyObject *self) {

  Py_CLEAR(((KosNativeFunction *) self)->name);
  Py_TYPE(self)->tp_free(self);
}


static PyObject *native_function_repr(PyObject *self) {

  return PyUnicode_FromFormat("<koskari native function \"%U\">",
                              ((KosNativeFunction *) self)->name);
}


static PyObject *native_method_repr(PyObject *self) {

  KosNativeFunction *nf = (KosNativeFunction *) self;

  return PyUnicode_FromFormat("<method \"%U\" of \"%s\" objects>",
                              nf->name, nf->owner->tp_name);
}


static PyObject *native_method_descr_get(
    PyObject *self,
    PyObject *obj,
    PyObject *owner) {

  (void) owner;

  if (! obj)
    return Py_NewRef(self);
  return KosBoundMethod_New(self, obj);
}


static PyObject *native_method_get_qualname(PyObject *self, void *closure) {

  KosNativeFunction *nf = (KosNativeFunction *) self;
  const char *owner = strrchr(nf->owner->tp_name, '.');

  (void) closure;
  return PyUnicode_FromFormat("%s.%U",
                              owner ? owner + 1 : nf->owner->tp_name,
                              nf->name);
}


static PyObject *native_get_doc(PyObject *self, void *closure) {

  const char *doc = ((KosNativeFunction *) self)->def->doc;

  (void) closure;
  if (! doc)
    Py_RETURN_NONE;
  return PyUnicode_FromString(doc);
}


/* The name a function has as an attribute of koskari.lib: its own
   with each dash an underscore, as KosNative_AddFunctions stores it. */
static PyObject *native_attr_name(PyObject *self) {

  PyObject *under = PyUnicode_FromString("_");
  PyObject *dash = PyUnicode_FromString("-");
  PyObject *attr = NULL;

  if (under && dash)
    attr = PyUnicode_Replace(KosNative_Name(self), dash, under, -1);
  Py_XDECREF(under);
  Py_XDECREF(dash);
  return attr;
}


/* A function is a global of koskari.lib: a copy is the function
   itself and a pickle names it, as for a builtin. */
static PyObject *native_function_reduce(PyObject *self, PyObject *ignored) {

  (void) ignored;
  return native_attr_name(self);
}


static PyObject *native_get_module(PyObject *self, void *closure) {

  (void) self;
  (void) closure;
  return PyUnicode_FromString("koskari.lib");
}


/* A copy is the method itself. A pickle names it by its qualified name
   in koskari.lib, and is refused when its type is not a global there. */
static PyObject *native_method_reduce(PyObject *self, PyObject *ignored) {

  (void) ignored;
  return native_method_get_qualname(self, NULL);
}


static PyMethodDef native_function_methods[] = {
  { "__reduce__", native_function_reduce, METH_NOARGS, NULL },
  { NULL, NULL, 0, NULL },
};


static PyMethodDef native_method_methods[] = {
  { "__reduce__", native_method_reduce, METH_NOARGS, NULL },
  { NULL, NULL, 0, NULL },
};


static PyMemberDef native_function_members[] = {
  { "__name__", T_OBJECT, offsetof(KosNativeFunction, name), READONLY,
    NULL },
  { "__qualname__", T_OBJECT, offsetof(KosNativeFunction, name), READONLY,
    NULL },
  { NULL, 0, 0, 0, NULL },
};


static PyMemberDef native_method_members[] = {
  { "__name__", T_OBJECT, offsetof(KosNativeFunction, name), READONLY,
    NULL },
  { "__objclass__", T_OBJECT, offsetof(KosNativeFunction, owner), READONLY,
    NULL },
  { NULL, 0, 0, 0, NULL },
};


static PyGetSetDef native_function_getsets[] = {
  { "__module__", native_get_module, NULL, NULL, NULL },
  { "__doc__", native_get_doc, NULL, NULL, NULL },
  { NULL, NULL, NULL, NULL, NULL },
};


static PyGetSetDef native_method_getsets[] = {
  { "__module__", native_get_module, NULL, NULL, NULL },
  { "__qualname__", native_method_get_qualname, NULL, NULL, NULL },
  { "__doc__", native_get_doc, NULL, NULL, NULL },
  { NULL, NULL, NULL, NULL, NULL },
};


static KosEvaluatedTypeObject KosNativeFunctionType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "koskari.lib.NativeFunction",
    .tp_basicsize = sizeof(KosNativeFunction),
    .tp_dealloc = native_dealloc,
    .tp_vectorcall_offset = offsetof(KosNativeFunction, vectorcall),
    .tp_repr = native_function_repr,
    .tp_call = PyVectorcall_Call,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_VECTORCALL,
    .tp_doc = "A function of the runtime, run on the calling evaluator"
              " when called from Koskari",
    .tp_methods = native_function_methods,
    .tp_members = native_function_members,
    .tp_getset = native_function_getsets,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
    .kc_vinstall = kos_vinstall_native_function,
    .kc_pycall = NULL,
    .kc_pyvectorcall = native_vectorcall,
  },
};


/* A native method: the function's layout over the same definition,
   as a method descriptor. It takes its receiver first, checked
   against the owner, and binds one when read through an instance. */
static KosEvaluatedTypeObject KosNativeMethodType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "koskari.lib.NativeMethod",
    .tp_basicsize = sizeof(KosNativeFunction),
    .tp_dealloc = native_dealloc,
    .tp_vectorcall_offset = offsetof(KosNativeFunction, vectorcall),
    .tp_repr = native_method_repr,
    .tp_call = PyVectorcall_Call,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_VECTORCALL
        | Py_TPFLAGS_METHOD_DESCRIPTOR,
    .tp_doc = "A method of a runtime type, run on the calling evaluator"
              " when called from Koskari",
    .tp_methods = native_method_methods,
    .tp_members = native_method_members,
    .tp_getset = native_method_getsets,
    .tp_descr_get = native_method_descr_get,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
    .kc_vinstall = kos_vinstall_native_method,
    .kc_pycall = NULL,
    .kc_pyvectorcall = native_vectorcall,
  },
};


/* Make the object of one definition: a method of owner, or a function
   when owner is NULL. */
static PyObject *native_new(const KosNativeDef *def, PyTypeObject *owner) {

  PyTypeObject *type = owner
      ? KOS_EVALUATED_PYTYPE(KosNativeMethodType)
      : KOS_EVALUATED_PYTYPE(KosNativeFunctionType);
  KosNativeFunction *nf = PyObject_New(KosNativeFunction, type);

  if (! nf)
    return NULL;

  nf->vectorcall = def->pycall ? def->pycall : native_vectorcall;
  nf->def = def;
  nf->owner = owner;
  nf->name = PyUnicode_InternFromString(def->name);
  if (! nf->name) {
    Py_DECREF(nf);
    return NULL;
  }
  return (PyObject *) nf;
}


int KosNative_AddFunctions(PyObject *mod, const KosNativeDef *defs) {

  for (; defs->name; defs++) {
    PyObject *fn = native_new(defs, NULL);
    PyObject *attr = fn ? native_attr_name(fn) : NULL;
    int failed = -1;

    if (attr)
      failed = PyObject_SetAttr(mod, attr, fn);

    Py_XDECREF(attr);
    Py_XDECREF(fn);
    if (failed)
      return -1;
  }
  return 0;
}


PyObject *KosNative_Reserved(PyObject *self, PyObject *args, PyObject *kwds) {

  (void) self;
  (void) args;
  (void) kwds;
  PyErr_SetString(PyExc_RuntimeError,
                  "a method reserved for the koskari runtime, which has"
                  " not provided it");
  return NULL;
}


int KosNative_AddMethods(PyTypeObject *owner, const KosNativeDef *defs) {

  for (; defs->name; defs++) {
    PyObject *fn = native_new(defs, owner);
    int failed;

    if (! fn)
      return -1;

    /* a store over a key the dict already holds: its storage stands */
    if (! PyDict_GetItemWithError(owner->tp_dict, KosNative_Name(fn))) {
      if (! PyErr_Occurred())
        PyErr_Format(PyExc_SystemError,
                     "%s reserves no method \"%s\" to add over",
                     owner->tp_name, defs->name);
      Py_DECREF(fn);
      return -1;
    }
    failed = PyDict_SetItem(owner->tp_dict, KosNative_Name(fn), fn);
    Py_DECREF(fn);
    if (failed)
      return -1;
  }

  PyType_Modified(owner);
  return 0;
}


int KosNative_RemoveMethods(PyTypeObject *owner, const KosNativeDef *defs) {

  if (! owner->tp_dict)
    return 0;

  for (; defs->name; defs++) {
    PyObject *found = PyDict_GetItemString(owner->tp_dict, defs->name);

    if (! found || ! KosNativeMethod_Check(found)
        || KosNative_DEF(found) != defs)
      continue;
    if (PyDict_SetItemString(owner->tp_dict, defs->name, Py_None) < 0)
      return -1;
  }

  PyType_Modified(owner);
  return 0;
}


/* === Unit lifecycle === */


int koskari_callable_init(PyObject *mod) {
  (void) mod;
  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosNativeFunctionType)) < 0)
    return -1;
  return PyType_Ready(KOS_EVALUATED_PYTYPE(KosNativeMethodType));
}


int koskari_callable_clear(PyObject *mod) {
  (void) mod;
  return 0;
}


// The end.
