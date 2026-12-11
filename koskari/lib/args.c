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
   Argument parsing for native callables (args.h).

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


#include "args.h"


/* The parameter a keyword names, or count when it names none. A
   positional-only parameter, named "", is never the answer. */
static Py_ssize_t args_index_of(
    PyObject *keyword,
    const char *const *names,
    Py_ssize_t count) {

  Py_ssize_t i;

  for (i = 0; i < count; i++) {
    if (names[i][0]
        && ! PyUnicode_CompareWithASCIIString(keyword, names[i]))
      break;
  }
  return i;
}


/* Refuse a call that left a required parameter without an argument,
   by its name, or by its place when it is positional-only. A call
   missing its first positional-only parameter was given nothing. */
static int args_missing(
    const char *fname,
    const char *const *names,
    Py_ssize_t index) {

  if (names[index][0])
    PyErr_Format(PyExc_TypeError,
                 "%s() missing positional argument: \"%s\"", fname,
                 names[index]);
  else if (! index)
    PyErr_Format(PyExc_TypeError, "%s() needs an argument", fname);
  else
    PyErr_Format(PyExc_TypeError,
                 "%s() missing positional-only argument %zd", fname,
                 index + 1);
  return -1;
}


int KosArgs_Parse(
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    const char *fname,
    const char *const *names,
    Py_ssize_t required,
    PyObject **out) {

  Py_ssize_t nkw = kwnames ? PyTuple_GET_SIZE(kwnames) : 0;
  Py_ssize_t count = 0;
  Py_ssize_t i;

  while (names[count])
    count++;

  if (nargs > count) {
    PyErr_Format(PyExc_TypeError,
                 "%s() takes at most %zd argument%s (%zd given)", fname,
                 count, count == 1 ? "" : "s", nargs);
    return -1;
  }

  for (i = 0; i < nargs; i++)
    out[i] = args[i];
  for (; i < count; i++)
    out[i] = NULL;

  for (i = 0; i < nkw; i++) {
    PyObject *keyword = PyTuple_GET_ITEM(kwnames, i);
    Py_ssize_t at;

    /* a spread dict's keys come through unchecked */
    if (! PyUnicode_Check(keyword)) {
      PyErr_SetString(PyExc_TypeError, "keywords must be strings");
      return -1;
    }
    at = args_index_of(keyword, names, count);

    if (at == count) {
      PyErr_Format(PyExc_TypeError,
                   "%s() got an unexpected keyword argument \"%U\"", fname,
                   keyword);
      return -1;
    }
    if (out[at]) {
      PyErr_Format(PyExc_TypeError,
                   "%s() got multiple values for argument \"%U\"", fname,
                   keyword);
      return -1;
    }
    out[at] = args[nargs + i];
  }

  for (i = 0; i < required; i++) {
    if (! out[i])
      return args_missing(fname, names, i);
  }
  return 0;
}


// The end.
