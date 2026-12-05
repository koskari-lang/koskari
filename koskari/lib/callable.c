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


int KosArgSpread_Init(
    KosArgSpread *spread,
    PyObject *args_tuple,
    PyObject *kwds_dict,
    PyObject **buf,
    Py_ssize_t bufcap) {

  Py_ssize_t nargs = args_tuple ? PyTuple_GET_SIZE(args_tuple) : 0;
  Py_ssize_t nkw = kwds_dict ? PyDict_Size(kwds_dict) : 0;
  PyObject **argv = buf;

  spread->nargs = nargs;
  spread->kwnames = NULL;
  spread->heap = NULL;
  spread->nheld = 0;
  spread->held_tuple = NULL;

  /* No keywords: the tuple's item array IS the vector. */
  if (! nkw) {
    spread->argv = nargs ? &PyTuple_GET_ITEM(args_tuple, 0) : NULL;
    return 0;
  }

  /* Keywords: extend the vector with the dict's values and name them
     through a kwnames tuple. */
  if (nargs + nkw > bufcap) {
    argv = PyMem_Malloc((size_t) (nargs + nkw) * sizeof(PyObject *));
    if (! argv) {
      PyErr_NoMemory();
      return -1;
    }
    spread->heap = argv;
  }

  spread->kwnames = PyTuple_New(nkw);
  if (! spread->kwnames) {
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


int KosKeywords_Update(PyObject *dst, PyObject *src) {

  PyObject *k, *v;
  Py_ssize_t pos = 0;
  PyObject *plain_src = NULL;

  if (! src)
    return 0;

  /* PyDict_Next reads the dict storage raw; a dict subclass that
     relays its reads, such as a module namespace, is copied into a
     plain dict first */
  if (! PyDict_CheckExact(src)) {
    plain_src = PyDict_New();
    if (! plain_src || PyDict_Update(plain_src, src) < 0) {
      Py_XDECREF(plain_src);
      return -1;
    }
    src = plain_src;
  }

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


/* === KosNativeMethod === */


typedef struct {
  PyObject_HEAD
  vectorcallfunc vectorcall;
  PyObject *name;                /* interned str */
  PyObject *pydescr;             /* CPython's descriptor over the C
                                    function: the Python side */
  PyTypeObject *owner;           /* borrowed: a static type; NULL for
                                    a function */
  const KosResumeKind *entry;    /* the first resume of the chain */
  uint8_t arg;                   /* KosNativeMethodArg */
} KosNativeMethod;


static KosEvaluatedTypeObject KosNativeMethodType;
static KosEvaluatedTypeObject KosNativeFunctionType;


int KosNativeMethod_Check(PyObject *obj) {
  return obj && Py_TYPE(obj) == KOS_EVALUATED_PYTYPE(KosNativeMethodType);
}


/* The name a refusal gives the callable: a method's with its type. */
static PyObject *native_method_display(KosNativeMethod *nm) {

  if (! nm->owner)
    return Py_NewRef(nm->name);
  return PyUnicode_FromFormat("%s.%U", nm->owner->tp_name, nm->name);
}


PyObject *KosNativeMethod_Name(PyObject *method) {
  return ((KosNativeMethod *) method)->name;
}


/* The call's argument count is wrong for the method. */
static KosOpResult native_method_bad_arity(
    KosNativeMethod *nm,
    const char *takes,
    Py_ssize_t given) {

  PyObject *display = native_method_display(nm);

  if (display) {
    PyErr_Format(PyExc_TypeError, "%U() takes %s%s (%zd given)", display,
                 takes, nm->owner ? "" : " after its first", given);
    Py_DECREF(display);
  }
  return EVAL_RAISE();
}


/**
   The install every native method shares: the receiver becomes the
   state of the entry resume on a native frame, and what the call
   carries is staged as that resume's delivery. A tail call's frame is
   the caller's own, reset.
*/
static KosOpResult kos_vinstall_native_method(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  KosNativeMethod *nm = (KosNativeMethod *) callable;
  const KosResumeKind *entry = nm->entry;
  PyObject *self;
  PyObject *value;

  if (kwnames && PyTuple_GET_SIZE(kwnames)) {
    PyErr_Format(PyExc_TypeError, "%U() takes no keyword arguments",
                 nm->name);
    return EVAL_RAISE();
  }

  if (nargs < 1) {
    PyErr_Format(PyExc_TypeError, "%U() needs an argument", nm->name);
    return EVAL_RAISE();
  }

  self = args[0];
  if (nm->owner && ! PyObject_TypeCheck(self, nm->owner)) {
    PyErr_Format(PyExc_TypeError,
                 "descriptor \"%U\" for \"%s\" objects does not apply to"
                 " a \"%s\" object",
                 nm->name, nm->owner->tp_name, Py_TYPE(self)->tp_name);
    return EVAL_RAISE();
  }

  switch ((KosNativeMethodArg) nm->arg) {
    case KOS_NATIVE_METHOD_NOARG:
      if (nargs != 1)
        return native_method_bad_arity(nm, "no arguments", nargs - 1);
      value = Py_NewRef(Py_None);
      break;

    case KOS_NATIVE_METHOD_OPTIONAL:
      /* nothing is staged for the short form: the entry is entered
         with NULL and no error, which it reads as no value */
      if (nargs != 1 && nargs != 2)
        return native_method_bad_arity(nm, "at most one argument",
                                       nargs - 1);
      value = (nargs == 2) ? Py_NewRef(args[1]) : NULL;
      break;

    case KOS_NATIVE_METHOD_VALUE:
      if (nargs != 2)
        return native_method_bad_arity(nm, "exactly one argument",
                                       nargs - 1);
      value = Py_NewRef(args[1]);
      break;

    case KOS_NATIVE_METHOD_RAISE: {
      PyObject *typ = NULL;

      if (nargs != 2)
        return native_method_bad_arity(nm, "exactly one argument",
                                       nargs - 1);
      if (KosExc_NormalizeThrow(args[1], NULL, NULL, &typ, &value) < 0)
        return EVAL_RAISE();
      Py_DECREF(typ);
      break;
    }

    case KOS_NATIVE_METHOD_THROW:
    default: {
      PyObject *typ = NULL;

      if (nargs < 2 || nargs > 4)
        return native_method_bad_arity(nm, "one to three arguments",
                                       nargs - 1);
      if (KosExc_NormalizeThrow(args[1], nargs > 2 ? args[2] : NULL,
                                nargs > 3 ? args[3] : NULL, &typ,
                                &value) < 0)
        return EVAL_RAISE();
      Py_DECREF(typ);
      break;
    }
  }

  /* the references are taken before the install: a tail call resets
     the frame the arguments were borrowed from */
  Py_INCREF(self);
  if (! KosContext_InstallNativeFrame(ctx, entry, self, 0, NULL,
                                      tail_call)) {
    Py_DECREF(self);
    Py_XDECREF(value);
    return EVAL_RAISE();
  }

  KosContext_StageDelivery(ctx, value);
  return EVAL_REPROLOGUE();
}


/* The Python side: CPython's descriptor over the C function, which
   checks the receiver and the arguments as it does for any method. */
static PyObject *native_method_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  return PyObject_Vectorcall(((KosNativeMethod *) self)->pydescr, args,
                             nargsf & ~PY_VECTORCALL_ARGUMENTS_OFFSET,
                             kwnames);
}


static void native_method_dealloc(PyObject *self) {

  KosNativeMethod *nm = (KosNativeMethod *) self;

  PyObject_GC_UnTrack(self);
  Py_CLEAR(nm->name);
  Py_CLEAR(nm->pydescr);
  Py_TYPE(self)->tp_free(self);
}


static int native_method_traverse(
    PyObject *self,
    visitproc visit,
    void *arg) {

  Py_VISIT(((KosNativeMethod *) self)->pydescr);
  return 0;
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


static PyObject *native_method_repr(PyObject *self) {

  KosNativeMethod *nm = (KosNativeMethod *) self;

  return PyUnicode_FromFormat("<method \"%U\" of \"%s\" objects>",
                              nm->name, nm->owner->tp_name);
}


static PyObject *native_method_get_qualname(PyObject *self, void *closure) {

  KosNativeMethod *nm = (KosNativeMethod *) self;
  const char *owner = strrchr(nm->owner->tp_name, '.');

  (void) closure;
  return PyUnicode_FromFormat("%s.%U",
                              owner ? owner + 1 : nm->owner->tp_name,
                              nm->name);
}


static PyObject *native_method_get_doc(PyObject *self, void *closure) {

  (void) closure;
  return PyObject_GetAttrString(((KosNativeMethod *) self)->pydescr,
                                "__doc__");
}


static PyMemberDef native_method_members[] = {
  { "__name__", T_OBJECT, offsetof(KosNativeMethod, name), READONLY, NULL },
  { NULL, 0, 0, 0, NULL },
};


static PyGetSetDef native_method_getsets[] = {
  { "__qualname__", native_method_get_qualname, NULL, NULL, NULL },
  { "__doc__", native_method_get_doc, NULL, NULL, NULL },
  { NULL, NULL, NULL, NULL, NULL },
};


static KosEvaluatedTypeObject KosNativeMethodType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "koskari.lib.NativeMethod",
    .tp_basicsize = sizeof(KosNativeMethod),
    .tp_dealloc = native_method_dealloc,
    .tp_vectorcall_offset = offsetof(KosNativeMethod, vectorcall),
    .tp_repr = native_method_repr,
    .tp_call = PyVectorcall_Call,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC
        | Py_TPFLAGS_HAVE_VECTORCALL | Py_TPFLAGS_METHOD_DESCRIPTOR,
    .tp_doc = "A method of a native type, run on the calling evaluator"
              " when called from Koskari",
    .tp_traverse = native_method_traverse,
    .tp_members = native_method_members,
    .tp_getset = native_method_getsets,
    .tp_descr_get = native_method_descr_get,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
    .kc_vinstall = kos_vinstall_native_method,
    .kc_pycall = NULL,
    .kc_pyvectorcall = native_method_vectorcall,
  },
};


static PyObject *native_function_repr(PyObject *self) {

  return PyUnicode_FromFormat("<koskari native function \"%U\">",
                              ((KosNativeMethod *) self)->name);
}


static PyGetSetDef native_function_getsets[] = {
  { "__doc__", native_method_get_doc, NULL, NULL, NULL },
  { NULL, NULL, NULL, NULL, NULL },
};


/* A native function: the method's layout and install with no owner,
   so the first argument is whatever the entry takes as its state, and
   no descriptor read: it does not bind. */
static KosEvaluatedTypeObject KosNativeFunctionType = {
  .type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "koskari.lib.NativeFunction",
    .tp_basicsize = sizeof(KosNativeMethod),
    .tp_dealloc = native_method_dealloc,
    .tp_vectorcall_offset = offsetof(KosNativeMethod, vectorcall),
    .tp_repr = native_function_repr,
    .tp_call = PyVectorcall_Call,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC
        | Py_TPFLAGS_HAVE_VECTORCALL,
    .tp_doc = "A native function run on the calling evaluator when"
              " called from Koskari",
    .tp_traverse = native_method_traverse,
    .tp_members = native_method_members,
    .tp_getset = native_function_getsets,
    .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
    .kc_vinstall = kos_vinstall_native_method,
    .kc_pycall = NULL,
    .kc_pyvectorcall = native_method_vectorcall,
  },
};


PyObject *KosNativeFunction_New(
    PyMethodDef *def,
    const KosResumeKind *entry,
    KosNativeMethodArg arg) {

  KosNativeMethod *nm = PyObject_GC_New(
      KosNativeMethod, KOS_EVALUATED_PYTYPE(KosNativeFunctionType));

  if (! nm)
    return NULL;

  nm->vectorcall = native_method_vectorcall;
  nm->owner = NULL;
  nm->entry = entry;
  nm->arg = (uint8_t) arg;
  nm->name = PyUnicode_InternFromString(def->ml_name);
  nm->pydescr = PyCFunction_New(def, NULL);
  PyObject_GC_Track((PyObject *) nm);

  if (! nm->name || ! nm->pydescr) {
    Py_DECREF(nm);
    return NULL;
  }
  return (PyObject *) nm;
}


int KosNativeMethod_Install(
    PyTypeObject *owner,
    const char *name,
    const KosResumeKind *entry,
    KosNativeMethodArg arg) {

  PyObject *found = PyDict_GetItemString(owner->tp_dict, name);
  KosNativeMethod *nm;
  int failed;

  if (! found) {
    PyErr_Format(PyExc_SystemError,
                 "%s defines no method \"%s\" to install over",
                 owner->tp_name, name);
    return -1;
  }
  if (KosNativeMethod_Check(found))
    return 0;

  nm = PyObject_GC_New(
      KosNativeMethod, KOS_EVALUATED_PYTYPE(KosNativeMethodType));
  if (! nm)
    return -1;

  nm->vectorcall = native_method_vectorcall;
  nm->owner = owner;
  nm->entry = entry;
  nm->arg = (uint8_t) arg;
  nm->name = PyUnicode_InternFromString(name);
  nm->pydescr = Py_NewRef(found);
  PyObject_GC_Track((PyObject *) nm);

  if (! nm->name) {
    Py_DECREF(nm);
    return -1;
  }

  /* a store over a key the dict already holds: its storage stands */
  failed = PyDict_SetItem(owner->tp_dict, nm->name, (PyObject *) nm);
  Py_DECREF(nm);
  if (failed)
    return -1;

  PyType_Modified(owner);
  return 0;
}


int KosNativeMethod_Uninstall(PyTypeObject *owner, const char *name) {

  PyObject *found;
  PyObject *pydescr;
  int failed;

  if (! owner->tp_dict)
    return 0;

  found = PyDict_GetItemString(owner->tp_dict, name);
  if (! found || ! KosNativeMethod_Check(found))
    return 0;

  pydescr = Py_NewRef(((KosNativeMethod *) found)->pydescr);
  failed = PyDict_SetItemString(owner->tp_dict, name, pydescr);
  Py_DECREF(pydescr);
  if (failed)
    return -1;

  PyType_Modified(owner);
  return 0;
}


/* === Unit lifecycle === */


int koskari_callable_init(PyObject *mod) {
  (void) mod;
  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosNativeMethodType)) < 0)
    return -1;
  return PyType_Ready(KOS_EVALUATED_PYTYPE(KosNativeFunctionType));
}


int koskari_callable_clear(PyObject *mod) {
  (void) mod;
  return 0;
}


// The end.
