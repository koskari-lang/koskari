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



#ifndef KOSKARI_ARGS_H
#define KOSKARI_ARGS_H


#include <Python.h>


/**
   Argument parsing for native callables: a call vector sorted into
   the parameters a native names.

   A native's install and its Python call both receive a call as a
   vector: nargs positionals in args, then one value per entry of
   kwnames. KosArgs_Parse reads that shape as it is, with no tuple or
   dict made, and answers with one object per parameter.

   :author: Christopher O'Brien <obriencj@gmail.com>
   :license: GNU General Public License v3
*/


/**
   Sort the arguments of a call into out, one entry per parameter.

   names is the callable's own list of parameter names, in positional
   order and ended by NULL. A name of "" is a positional-only
   parameter, which no keyword reaches. The first required parameters
   must be given; the rest are optional. fname names the callable in
   an error.

   A positional fills the parameter at its index. A keyword fills the
   parameter it names. out[i] is the argument for names[i], borrowed
   from the vector, or NULL for an optional parameter not given.

   Refused with TypeError: more positionals than parameters; a keyword
   that names no parameter; a parameter given by position and by name;
   a required parameter not given.

   kwnames may be NULL. Returns 0, or -1 with the error set, out then
   holding nothing to rely on.
*/
int KosArgs_Parse(
    PyObject *const *args,
    Py_ssize_t nargs,
    PyObject *kwnames,
    const char *fname,
    const char *const *names,
    Py_ssize_t required,
    PyObject **out);


#endif /* KOSKARI_ARGS_H */


// The end.
