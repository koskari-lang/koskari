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
  koskari.lib values

  Native values objects for multiple return values

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/


#include "lib.h"


/* === helper function === */


static PyObject *kos_quoted(PyObject *u) {
  /*
    Return a quoted string representation for error messages.
    Returns new reference.
  */
  PyObject *repr = PyObject_Repr(u);
  return repr;
}


/* === values type methods === */


static PyObject *values_from_owned(PyObject *args, PyObject *kwds);


static PyObject *values_new(
    PyTypeObject *type,
    PyObject *args,
    PyObject *kwds) {

  (void)type;  // to let the compiler know we're not using it
  return KosValues_New(args, kwds);
}


static void values_dealloc(PyObject *self) {
  PyObject_GC_UnTrack(self);
  Py_TRASHCAN_BEGIN(self, values_dealloc);

  Py_CLEAR(KosValues_ARGS(self));
  Py_CLEAR(KosValues_KWDS(self));

  PyObject_GC_Del(self);
  Py_TRASHCAN_END;
}


static int values_traverse(PyObject *self, visitproc visit, void *arg) {
  Py_VISIT(KosValues_ARGS(self));
  Py_VISIT(KosValues_KWDS(self));
  return 0;
}


static int values_clear(PyObject *self) {
  Py_CLEAR(KosValues_ARGS(self));
  Py_CLEAR(KosValues_KWDS(self));
  return 0;
}


static PyObject *values_iter(PyObject *self) {
  return PyObject_GetIter(KosValues_ARGS(self));
}


static Py_ssize_t values_args_length(PyObject *self) {
  return PyTuple_GET_SIZE(KosValues_ARGS(self));
}


static PyObject *values_args_getitem(PyObject *self, Py_ssize_t index) {
  return PySequence_GetItem(KosValues_ARGS(self), index);
}


static Py_ssize_t values_kwds_length(PyObject *self) {
  PyObject *kwds = KosValues_KWDS(self);
  return kwds ? PyDict_Size(kwds) : 0;
}


static PyObject *values_kwds_getitem(
    PyObject *self,
    PyObject *key) {

  if (PyLong_CheckExact(key)) {
    Py_ssize_t index = PyLong_AsSsize_t(key);

    /* an int outside ssize_t converts to -1 with OverflowError set,
      which is an error, not the last item */
    if (index == -1 && PyErr_Occurred())
      return NULL;
    return PySequence_GetItem(KosValues_ARGS(self), index);

  } else {
    PyObject *kwds = KosValues_KWDS(self);
    PyObject *result = kwds ? PyDict_GetItem(kwds, key) : NULL;

    if (result) {
      Py_INCREF(result);
      return result;

    } else {
      /* we do our own error handling because result could be NULL
        either because there was a NULL keyword dict, or because of
        an actual NULL result from GetItem. in either of those cases,
        we want to emit the same KeyError */
      PyObject *quoted = kos_quoted(key);
      PyErr_SetObject(PyExc_KeyError, quoted);
      Py_XDECREF(quoted);
      return NULL;
    }
  }
}


/**
  The Python vectorcall entry, and the type's tp_call through
  PyVectorcall_Call: the first argument is the target, called with
  the stored arguments merged in by the same spread the install uses.
*/
static PyObject *values_vectorcall(
    PyObject *self,
    PyObject *const *args,
    size_t nargsf,
    PyObject *kwnames) {

  KosValues *s = (KosValues *) self;
  Py_ssize_t nargs = PyVectorcall_NARGS(nargsf);
  PyObject *small[16];
  KosArgSpread spread;
  PyObject *result;

  if (nargs < 1) {
  PyErr_SetString(PyExc_TypeError, "values objects must be called with"
          " at least one argument, the function to apply");
  return NULL;
  }

  if (KosArgSpread_InitMerged(
      &spread, KosValues_ARGS(s), KosValues_KWDS(s), args + 1, nargs - 1,
      kwnames, small, 16) < 0)
  return NULL;
  result = PyObject_Vectorcall(
    args[0], spread.argv, (size_t) spread.nargs, spread.kwnames);
  KosArgSpread_Clear(&spread);
  return result;
}


/* === KosCallable install === */


/**
  Evaluator install: the first argument is the target, called through
  the evaluator's call entry with the stored arguments merged in. The
  merge is one borrowed vector, built beside the call.
*/
static KosOpResult values_kos_vinstall(
    KosContext *ctx,
    PyObject *callable,
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    int tail_call) {

  KosValues *s = (KosValues *) callable;
  PyObject *small[16];
  KosArgSpread spread;
  KosOpResult r;

  if (nargs < 1) {
  PyErr_SetString(PyExc_TypeError, "values objects must be called with"
          " at least one argument, the function to apply");
  return EVAL_RAISE();
  }

  if (KosArgSpread_InitMerged(
      &spread, KosValues_ARGS(s), KosValues_KWDS(s), args + 1, nargs - 1,
      kwnames, small, 16) < 0)
  return EVAL_RAISE();
  r = KosContext_Call(
    ctx, args[0], spread.argv, spread.nargs, spread.kwnames, tail_call,
    NULL, NULL);
  KosArgSpread_Clear(&spread);
  return r;
}


static PyObject *values_repr(PyObject *self) {

  /* "values()"
    "values(1, 2, 3)"
    "values(foo=4, bar=5)"
    "values(1, 2, 3, foo=4, bar=5)" */
  return KosUtils_ReprCallForm(
      "values", NULL, KosValues_ARGS(self), KosValues_KWDS(self), 0);
}


static Py_hash_t values_hash(PyObject *self) {
  KosValues *s = (KosValues *) self;
  Py_uhash_t result = KosValues_HASHED(s), khash;
  PyObject *tmp, *frozen;

  if (result == 0) {
    result = PyObject_Hash(KosValues_ARGS(s));
    if (result == (Py_uhash_t) -1)
      return -1;

    if (KosValues_KWDS(s) && PyDict_Size(KosValues_KWDS(s))) {
      tmp = _PyDictView_New(KosValues_KWDS(s), &PyDictItems_Type);
      if (! tmp)
        return -1;

      frozen = PyFrozenSet_New(tmp);
      Py_DECREF(tmp);

      if (! frozen)
        return -1;

      khash = PyObject_Hash(frozen);
      Py_DECREF(frozen);

      if (khash == (Py_uhash_t) -1)
        return -1;

      /* I stole these magic numbers from tuplehash */
      result = (result ^ khash) * _PyHASH_MULTIPLIER;
      result += 97531UL;

      if (result == (Py_uhash_t) -1)
        result = (Py_uhash_t) -2;
    }

    KosValues_HASHED(s) = result;
  }

  return result;
}


static long values_eq(PyObject *self, PyObject *other) {
  KosValues *s = (KosValues *) self;
  long answer = 0;

  if (self == other) {
    /* identity is equality, yes */
    answer = 1;

  } else if (KosValues_CheckExact(other)) {
    KosValues *o = (KosValues *) other;

    /* when comparing two values against each other, we'll just
      compare their positionals and keywords. We'll actually do the
      keywords check first, because it has a quick NULL-check */

    /* no keywords is no dict or an empty one, the reading the hash
      and the tuple comparison take */
    PyObject *skw = KosValues_KWDS(s);
    PyObject *okw = KosValues_KWDS(o);
    if (skw && ! PyDict_Size(skw))
      skw = NULL;
    if (okw && ! PyDict_Size(okw))
      okw = NULL;

    if (skw && okw) {
      answer = PyObject_RichCompareBool(skw, okw, Py_EQ);
    } else {
      answer = (skw == okw);
    }

    /* a -1 from the keywords comparison propagates as is */
    if (answer > 0)
      answer = PyObject_RichCompareBool(KosValues_ARGS(s), KosValues_ARGS(o), Py_EQ);

  } else if (PyTuple_CheckExact(other)) {
    /* comparing against a tuple is fine, so long as keywords either
      are NULL or empty. */

    if ((! KosValues_KWDS(s)) || (! PyDict_Size(KosValues_KWDS(s))))
      answer = PyObject_RichCompareBool(KosValues_ARGS(s), other, Py_EQ);

  } else if (PyDict_CheckExact(other)) {
    /* comparing against a dict is fine, so long as positionals is
      empty. */

    if (KosValues_KWDS(s)) {
      if (! PyTuple_GET_SIZE(KosValues_ARGS(s)))
        answer = PyObject_RichCompareBool(KosValues_KWDS(s), other, Py_EQ);

    } else {
      /* we'll say a NULL keywords is equal to an empty dict */
      answer = (! PyTuple_GET_SIZE(KosValues_ARGS(s))) && \
        (! PyDict_Size(other));
    }
  }

  return answer;
}


static PyObject *values_richcomp(PyObject *self, PyObject *other, int op) {
  if (op == Py_EQ || op == Py_NE) {
    long eq = values_eq(self, other);
    if (eq < 0)
      return NULL;
    return PyBool_FromLong(op == Py_EQ ? eq : ! eq);

  } else {
    PyErr_SetString(PyExc_TypeError, "unsupported values comparison");
    return NULL;
  }
}


static int values_bool(PyObject *self) {
  PyObject *args = KosValues_ARGS(self);
  PyObject *kwds = KosValues_KWDS(self);

  return !!((kwds && PyDict_Size(kwds)) ||
        (args && PyTuple_GET_SIZE(args)));
}


static PyObject *values_add(PyObject *left, PyObject *right) {
  PyObject *args = NULL, *kwds = NULL, *tmp;

  if (KosValues_CheckExact(left)) {
    KosValues *s = (KosValues *) left;

    if (KosValues_CheckExact(right)) {
      KosValues *o = (KosValues *) right;

      args = PySequence_Concat(KosValues_ARGS(s), KosValues_ARGS(o));
      if (! args)
        return NULL;

      if (KosValues_KWDS(o)) {
        kwds = KosValues_KWDS(s) ? PyDict_Copy(KosValues_KWDS(s)) : PyDict_New();
        if (! kwds || PyDict_Update(kwds, KosValues_KWDS(o)) < 0) {
          Py_XDECREF(kwds);
          Py_DECREF(args);
          return NULL;
        }
      } else {
        kwds = KosValues_KWDS(s);
        Py_XINCREF(kwds);
      }

    } else if (PyDict_Check(right)) {
      args = KosValues_ARGS(s);
      Py_INCREF(args);

      /* the dict's keys pass the keyword check values(**kwds)
        applies; the merged keywords are all str after this */
      kwds = KosValues_KWDS(s) ? PyDict_Copy(KosValues_KWDS(s)) : PyDict_New();
      if (! kwds || KosKeywords_Update(kwds, right) < 0) {
        Py_XDECREF(kwds);
        Py_DECREF(args);
        return NULL;
      }

    } else {
      tmp = PySequence_Tuple(right);
      if (! tmp)
        return NULL;

      args = PySequence_Concat(KosValues_ARGS(s), tmp);
      Py_DECREF(tmp);

      if (! args)
        return NULL;

      kwds = KosValues_KWDS(s);
      Py_XINCREF(kwds);
    }

  } else if (KosValues_CheckExact(right)) {
    KosValues *s = (KosValues *) right;

    if (PyDict_Check(left)) {
      args = KosValues_ARGS(s);
      Py_INCREF(args);

      /* the dict's keys pass the keyword check, then the values'
        own keywords override them */
      kwds = PyDict_New();
      if (! kwds || KosKeywords_Update(kwds, left) < 0
        || (KosValues_KWDS(s)
          && PyDict_Update(kwds, KosValues_KWDS(s)) < 0)) {
        Py_XDECREF(kwds);
        Py_DECREF(args);
        return NULL;
      }

    } else {
      tmp = PySequence_Tuple(left);
      if (! tmp)
        return NULL;

      args = PySequence_Concat(tmp, KosValues_ARGS(s));
      Py_DECREF(tmp);

      if (! args)
        return NULL;

      kwds = KosValues_KWDS(s);
      Py_XINCREF(kwds);
    }

  } else {
    PyErr_SetString(PyExc_TypeError, "values_add invoked with no values");
    return NULL;
  }

  /* a merge that left no keywords stores none: the dict is released
    rather than kept empty */
  if (kwds && ! PyDict_Size(kwds))
    Py_CLEAR(kwds);

  return values_from_owned(args, kwds);
}


static PyObject *values_keys(PyObject *self, PyObject *_noargs) {
  (void)_noargs;

  KosValues *s = (KosValues *) self;
  PyObject *tmp, *result = NULL;

  if (KosValues_KWDS(s)) {
    /* this is what the default keys() impl on dict does. The
      PyDict_Keys API creates a list, which we don't want to do. */
    result = _PyDictView_New(KosValues_KWDS(s), &PyDictKeys_Type);

  } else {
    /* a cheap empty iterator */
    tmp = PyTuple_New(0);
    result = PyObject_GetIter(tmp);
    Py_DECREF(tmp);
  }

  return result;
}


/**
  __kos_repr__: the constructing s-expression, "(values 1 2 kwd: 3)",
  with the elements rendered through the recursive kos form and
  keywords as name-plus-colon tokens
*/
static PyObject *values_kos_repr(
        PyObject *self,
        PyObject *Py_UNUSED(ignored)) {

  PyObject *result;

  int status = Py_ReprEnter(self);
  if (status != 0)
    return (status < 0) ? NULL : PyUnicode_FromString("...");

  result = KosUtils_ReprCallForm(
      "values", NULL, KosValues_ARGS(self), KosValues_KWDS(self), 1);
  Py_ReprLeave(self);
  return result;
}


static PyMethodDef values_methods[] = {
  { "keys", (PyCFunction) values_keys, METH_NOARGS,
    "V.keys()" },

  { "__kos_repr__", values_kos_repr, METH_NOARGS,
    "V.__kos_repr__() -> str\n"
    "The constructing s-expression form" },

  { NULL, NULL, 0, NULL },
};


static PyNumberMethods values_as_number = {
  .nb_bool = (inquiry) values_bool,
  .nb_add = values_add,
};


static PySequenceMethods values_as_sequence = {
  .sq_length = values_args_length,
  .sq_item = values_args_getitem,
};


static PyMappingMethods values_as_mapping = {
  .mp_length = values_kwds_length,
  .mp_subscript = values_kwds_getitem,
};


KosEvaluatedTypeObject KosValuesType = {
  .type = {
  PyVarObject_HEAD_INIT(NULL, 0)

  .tp_name = "koskari.lib.values",
  .tp_basicsize = sizeof(KosValues),
  .tp_itemsize = 0,

  .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC
    | Py_TPFLAGS_HAVE_VECTORCALL,
  .tp_methods = values_methods,
  .tp_new = values_new,
  .tp_dealloc = values_dealloc,
  .tp_traverse = values_traverse,
  .tp_clear = values_clear,

  .tp_iter = values_iter,
  .tp_hash = values_hash,
  .tp_as_number = &values_as_number,
  .tp_as_sequence = &values_as_sequence,
  .tp_as_mapping = &values_as_mapping,

  .tp_call = PyVectorcall_Call,
  .tp_vectorcall_offset = offsetof(KosValues, vectorcall),
  .tp_repr = values_repr,
  .tp_richcompare = values_richcomp,
  .tp_base = KOS_EVALUATED_PYTYPE(KosEvaluatedType),
  },
  .kos_call = {
  .kc_vinstall = values_kos_vinstall,
  .kc_pycall = NULL,
  .kc_pyvectorcall = values_vectorcall,
  },
};


/**
  The values object over args, a tuple, and kwds, a dict of str keys
  or NULL. Steals both, also on failure. An empty kwds is released and
  stored as none.
*/
static PyObject *values_from_owned(PyObject *args, PyObject *kwds) {

  KosValues *self = PyObject_GC_New(
      KosValues, KOS_EVALUATED_PYTYPE(KosValuesType));

  if (! self) {
    Py_DECREF(args);
    Py_XDECREF(kwds);
    return NULL;
  }

  if (kwds && ! PyDict_GET_SIZE(kwds))
    Py_CLEAR(kwds);

  KosValues_ARGS(self) = args;
  KosValues_KWDS(self) = kwds;
  KosValues_HASHED(self) = 0;
  self->vectorcall = values_vectorcall;

  PyObject_GC_Track((PyObject *) self);
  return (PyObject *) self;
}


PyObject *KosValues_New(PyObject *args, PyObject *kwds) {
  PyObject *tup;
  PyObject *copy = NULL;

  if (! args) {
    PyErr_SetString(PyExc_TypeError, "values require arguments");
    return NULL;
  }

  tup = PySequence_Tuple(args);
  if (! tup)
    return NULL;

  if (kwds) {
    copy = PyDict_New();
    if (! copy || KosKeywords_Update(copy, kwds) < 0) {
      Py_XDECREF(copy);
      Py_DECREF(tup);
      return NULL;
    }
  }

  return values_from_owned(tup, copy);
}


PyObject *KosValues_FromParts(PyObject *args, PyObject *kwds) {
  PyObject *key, *val;
  Py_ssize_t pos = 0;

  if (kwds) {
    while (PyDict_Next(kwds, &pos, &key, &val)) {
      if (PyUnicode_CheckExact(key))
        continue;

      /* a key that is no plain str: the copy refuses one that is no
         str at all and keeps a str subclass as a plain str */
      PyObject *copy = PyDict_New();

      if (! copy || KosKeywords_Update(copy, kwds) < 0) {
        Py_XDECREF(copy);
        Py_DECREF(args);
        Py_DECREF(kwds);
        return NULL;
      }
      Py_SETREF(kwds, copy);
      break;
    }
  }

  return values_from_owned(args, kwds);
}


PyObject *KosValues_PackVector(
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames) {

  Py_ssize_t nkw = kwnames ? PyTuple_GET_SIZE(kwnames) : 0;
  PyObject *tup;
  PyObject *kwds;
  PyObject *result;
  Py_ssize_t i;

  if (! nkw) {
    if (nargs == 0)
      Py_RETURN_NONE;
    if (nargs == 1)
      return Py_NewRef(args[0]);
    tup = PyTuple_New(nargs);
    if (! tup)
      return NULL;
    for (i = 0; i < nargs; i++)
      PyTuple_SET_ITEM(tup, i, Py_NewRef(args[i]));
    return tup;
  }

  tup = PyTuple_New(nargs);
  if (! tup)
    return NULL;
  for (i = 0; i < nargs; i++)
    PyTuple_SET_ITEM(tup, i, Py_NewRef(args[i]));

  kwds = PyDict_New();
  if (! kwds) {
    Py_DECREF(tup);
    return NULL;
  }
  for (i = 0; i < nkw; i++) {
    if (PyDict_SetItem(kwds, PyTuple_GET_ITEM(kwnames, i),
              args[nargs + i]) < 0) {
      Py_DECREF(kwds);
      Py_DECREF(tup);
      return NULL;
    }
  }

  result = KosValues_New(tup, kwds);
  Py_DECREF(kwds);
  Py_DECREF(tup);
  return result;
}


PyObject *KosValues_PackTuple(PyObject *args, PyObject *kwds) {

  Py_ssize_t nargs = args ? PyTuple_GET_SIZE(args) : 0;

  if (kwds && PyDict_GET_SIZE(kwds)) {
    PyObject *result;
    PyObject *tup = args ? Py_NewRef(args) : PyTuple_New(0);

    if (! tup)
      return NULL;
    result = KosValues_New(tup, kwds);
    Py_DECREF(tup);
    return result;
  }
  if (nargs == 0)
    Py_RETURN_NONE;
  if (nargs == 1)
    return Py_NewRef(PyTuple_GET_ITEM(args, 0));
  return Py_NewRef(args);
}


int koskari_values_init(PyObject *mod) {
  if (! mod)
    return -1;

  if (PyType_Ready(KOS_EVALUATED_PYTYPE(KosValuesType)))
    return -1;

  PyObject *dict = PyModule_GetDict(mod);
  PyDict_SetItemString(
      dict, "values", (PyObject *) KOS_EVALUATED_PYTYPE(KosValuesType));

  return 0;
}


int koskari_values_clear(PyObject *mod) {
  (void)mod;

  return 0;
}


// The end.
