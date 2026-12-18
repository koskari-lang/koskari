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
   Tests for KosArgs_Parse: a call vector sorted into a native's
   parameters, by position and by name, and each refusal.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


#include "test_harness.h"
#include "../../koskari/lib/lib.h"


/* === helpers === */


/* three parameters: one positional-only and required, two that may
   be named, the last optional */
static const char *const names[] = { "", "second", "third", NULL };


/* Does the pending error's message contain text? Clears the error. */
static int error_says(const char *text) {

  PyObject *typ, *exc, *tb, *msg;
  int found = 0;

  if (! PyErr_ExceptionMatches(PyExc_TypeError)) {
    PyErr_Clear();
    return 0;
  }

  PyErr_Fetch(&typ, &exc, &tb);
  PyErr_NormalizeException(&typ, &exc, &tb);
  msg = exc ? PyObject_Str(exc) : NULL;
  if (msg) {
    const char *utf = PyUnicode_AsUTF8(msg);
    found = utf && strstr(utf, text) != NULL;
  }
  Py_XDECREF(msg);
  Py_XDECREF(typ);
  Py_XDECREF(exc);
  Py_XDECREF(tb);
  PyErr_Clear();
  return found;
}


/* === tests === */


static int test_args_positionals(void) {

  PyObject *a = PyLong_FromLong(1);
  PyObject *b = PyLong_FromLong(2);
  PyObject *c = PyLong_FromLong(3);
  PyObject *vec[3] = { a, b, c };
  PyObject *out[3] = { NULL, NULL, NULL };

  TEST_ASSERT(KosArgs_Parse(vec, 3, NULL, "f", names, 2, out) == 0,
              "three positionals parse");
  TEST_ASSERT_SAME(out[0], a, "first");
  TEST_ASSERT_SAME(out[1], b, "second");
  TEST_ASSERT_SAME(out[2], c, "third");

  out[2] = a;
  TEST_ASSERT(KosArgs_Parse(vec, 2, NULL, "f", names, 2, out) == 0,
              "two positionals parse");
  TEST_ASSERT_NULL(out[2], "an optional parameter not given is NULL");

  Py_DECREF(a);
  Py_DECREF(b);
  Py_DECREF(c);
  return 0;
}


static int test_args_keywords(void) {

  PyObject *a = PyLong_FromLong(1);
  PyObject *b = PyLong_FromLong(2);
  PyObject *c = PyLong_FromLong(3);
  PyObject *kw_both = Py_BuildValue("(ss)", "third", "second");
  PyObject *kw_third = Py_BuildValue("(s)", "third");
  PyObject *kw_none = PyTuple_New(0);
  PyObject *vec[3] = { a, c, b };
  PyObject *out[3] = { NULL, NULL, NULL };

  TEST_ASSERT_NOT_NULL(kw_both, "keyword names");
  TEST_ASSERT_NOT_NULL(kw_third, "keyword name");
  TEST_ASSERT_NOT_NULL(kw_none, "no keyword names");

  /* f(a, third=c, second=b) */
  TEST_ASSERT(KosArgs_Parse(vec, 1, kw_both, "f", names, 2, out) == 0,
              "keywords in any order parse");
  TEST_ASSERT_SAME(out[0], a, "first by position");
  TEST_ASSERT_SAME(out[1], b, "second by name");
  TEST_ASSERT_SAME(out[2], c, "third by name");

  /* f(a, c, third=b) */
  TEST_ASSERT(KosArgs_Parse(vec, 2, kw_third, "f", names, 2, out) == 0,
              "positionals then a keyword parse");
  TEST_ASSERT_SAME(out[1], c, "second by position");
  TEST_ASSERT_SAME(out[2], b, "third by name");

  TEST_ASSERT(KosArgs_Parse(vec, 2, kw_none, "f", names, 2, out) == 0,
              "an empty tuple of names is no keywords");
  TEST_ASSERT_NULL(out[2], "third not given");

  Py_DECREF(kw_both);
  Py_DECREF(kw_third);
  Py_DECREF(kw_none);
  Py_DECREF(a);
  Py_DECREF(b);
  Py_DECREF(c);
  return 0;
}


static int test_args_refusals(void) {

  PyObject *a = PyLong_FromLong(1);
  PyObject *b = PyLong_FromLong(2);
  PyObject *kw_second = Py_BuildValue("(s)", "second");
  PyObject *kw_third = Py_BuildValue("(s)", "third");
  PyObject *kw_other = Py_BuildValue("(s)", "other");
  PyObject *kw_empty = Py_BuildValue("(s)", "");
  PyObject *vec[4] = { a, b, a, b };
  static const char *const places[] = { "", "", NULL };
  PyObject *out[3];

  TEST_ASSERT(KosArgs_Parse(vec, 4, NULL, "f", names, 2, out) < 0,
              "too many positionals are refused");
  TEST_ASSERT(error_says("f() takes at most 3 arguments (4 given)"),
              "the refusal counts them");

  TEST_ASSERT(KosArgs_Parse(vec, 1, kw_other, "f", names, 2, out) < 0,
              "an unknown keyword is refused");
  TEST_ASSERT(error_says("unexpected keyword argument \"other\""),
              "the refusal names it");

  TEST_ASSERT(KosArgs_Parse(vec, 1, kw_empty, "f", names, 2, out) < 0,
              "a keyword cannot reach a positional-only parameter");
  TEST_ASSERT(error_says("unexpected keyword argument"),
              "it is refused as unknown");

  /* f(a, b, second=a) */
  TEST_ASSERT(KosArgs_Parse(vec, 2, kw_second, "f", names, 2, out) < 0,
              "a parameter given twice is refused");
  TEST_ASSERT(error_says("multiple values for argument \"second\""),
              "the refusal names it");

  /* f(a, third=b) */
  TEST_ASSERT(KosArgs_Parse(vec, 1, kw_third, "f", names, 2, out) < 0,
              "a missing required parameter is refused");
  TEST_ASSERT(error_says("missing positional argument: \"second\""),
              "the refusal names it");

  TEST_ASSERT(KosArgs_Parse(vec, 0, NULL, "f", names, 2, out) < 0,
              "a missing positional-only parameter is refused");
  TEST_ASSERT(error_says("f() needs an argument"),
              "the refusal says the call gave nothing");

  TEST_ASSERT(KosArgs_Parse(vec, 1, NULL, "f", places, 2, out) < 0,
              "a later missing positional-only parameter is refused");
  TEST_ASSERT(error_says("missing positional-only argument 2"),
              "the refusal gives its place");

  Py_DECREF(kw_second);
  Py_DECREF(kw_third);
  Py_DECREF(kw_other);
  Py_DECREF(kw_empty);
  Py_DECREF(a);
  Py_DECREF(b);
  return 0;
}


/* === suite entry point === */


int run_args_tests(void) {

  BEGIN_TEST_SUITE("KosArgs Tests");

  RUN_TEST(test_args_positionals);
  RUN_TEST(test_args_keywords);
  RUN_TEST(test_args_refusals);

  return 0;
}


// The end.
