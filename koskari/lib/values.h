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


#ifndef KOSKARI_VALUES_H
#define KOSKARI_VALUES_H


#include <Python.h>

#include "callable.h"


/* === values structure === */


typedef struct KosValues {
  PyObject_HEAD

  PyObject *args;
  PyObject *kwds;
  Py_uhash_t hashed;
  vectorcallfunc vectorcall;
} KosValues;


#define KosValues_ARGS(v)   (((KosValues *)(v))->args)
#define KosValues_KWDS(v)   (((KosValues *)(v))->kwds)
#define KosValues_HASHED(v) (((KosValues *)(v))->hashed)


/* === type objects === */


extern KosEvaluatedTypeObject KosValuesType;


/* === type check macros === */


#define KosValues_Check(obj)                                            \
  ((obj) && PyType_IsSubtype((obj)->ob_type,                            \
                             KOS_EVALUATED_PYTYPE(KosValuesType)))

#define KosValues_CheckExact(obj)                                       \
  ((obj) && ((obj)->ob_type == KOS_EVALUATED_PYTYPE(KosValuesType)))


/* === public API === */


PyObject *KosValues_New(PyObject *args, PyObject *kwds);


/**
   The values object over parts the caller gives up: args, an exact
   tuple, and kwds, an exact dict no one else holds, or NULL. Steals
   both, also on failure, and copies neither unless a key is no plain
   str: a str subclass key is kept as a plain str, and any other key
   raises TypeError, as values(**kwds) does. An empty kwds is stored
   as none.

   :return: new reference, or NULL with an exception set
*/
PyObject *KosValues_FromParts(PyObject *args, PyObject *kwds);


/**
   The value a multi-value delivery carries, as return and yield build
   it: None for no arguments, the one argument itself, a tuple of two
   or more, and a values instance over all of them whenever keywords
   are present. Vectorcall shape: nargs positionals in args, followed
   by one value per name in kwnames (NULL or empty for none).

   :return: new reference, or NULL with an exception set
*/
PyObject *KosValues_PackVector(
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames);


/**
   KosValues_PackVector for the tp_call shape: a tuple of positionals
   and a keyword dict, NULL or empty for none.

   :return: new reference, or NULL with an exception set
*/
PyObject *KosValues_PackTuple(PyObject *args, PyObject *kwds);


/* === unit lifecycle === */


int koskari_values_init(PyObject *mod);
int koskari_values_clear(PyObject *mod);


#endif


// The end.
