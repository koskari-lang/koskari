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


#ifndef KOSKARI_ATOM_H
#define KOSKARI_ATOM_H


#include <Python.h>


/* === interned atom base structure === */


typedef struct KosInternedAtom {
  PyObject_HEAD

  PyObject *name;
} KosInternedAtom;


#define KosInternedAtom_NAME(o) (((KosInternedAtom *)(o))->name)


/* === gensym structure === */


/**
   A symbol scoped by expansion marks. The inherited name is the
   derived spelling, base followed by one "#hex" group per mark. A
   gensym is in no table: it is unique by being an object, two made
   from the same base and marks are distinct, and the symbol of its
   spelling is a plain symbol.
*/
typedef struct KosGensym {
  KosInternedAtom atom;

  PyObject *base;    /* the interned symbol it spells */
  PyObject *marks;   /* tuple of int, outermost expansion first */
  PyObject *origin;  /* str, the name of the module whose template
                        wrote the symbol, or NULL */
  PyObject *parent;  /* the atom it was derived from: the gensym
                        under its marks less the newest, or its base */
} KosGensym;


#define KosGensym_BASE(o) (((KosGensym *)(o))->base)
#define KosGensym_MARKS(o) (((KosGensym *)(o))->marks)
#define KosGensym_ORIGIN(o) (((KosGensym *)(o))->origin)
#define KosGensym_PARENT(o) (((KosGensym *)(o))->parent)


/* === keyword structure === */


/**
   A keyword. The inherited name is its plain spelling, always. One
   built on a gensym holds that gensym, shares its name with the plain
   keyword of the base, and is not interned; every other keyword holds
   nothing and is the one interned keyword of its name.
*/
typedef struct KosKeyword {
  KosInternedAtom atom;

  PyObject *symbol;  /* the gensym it was built on, or NULL */
} KosKeyword;


#define KosKeyword_SYMBOL(o) (((KosKeyword *)(o))->symbol)


/* === type objects === */


extern PyTypeObject KosSymbolType;
extern PyTypeObject KosKeywordType;
extern PyTypeObject KosGensymType;


/* === type check macros === */


/* neither symbol nor gensym is a base type, so gensym is the one
   subtype and the check is two pointer compares */
#define KosSymbol_Check(obj)                                    \
  ((obj) && ((obj)->ob_type == &KosSymbolType                   \
             || (obj)->ob_type == &KosGensymType))

#define KosSymbol_CheckExact(obj)               \
  ((obj) && ((obj)->ob_type == &KosSymbolType))

#define KosKeyword_CheckExact(obj)              \
  ((obj) && ((obj)->ob_type == &KosKeywordType))

/* keyword is not a base type and has no subtype, so the check is the
   exact one. BASETYPE on keyword, or a type derived from it, must
   change this. */
#define KosKeyword_Check(obj) KosKeyword_CheckExact(obj)

/* gensym is not a base type, so the check is one pointer compare */
#define KosGensym_Check(obj)                                    \
  ((obj) && Py_IS_TYPE((obj), &KosGensymType))


/* === public API === */


PyObject *KosSymbol_FromString(PyObject *name);

/**
   The keyword of name. A keyword is returned as it is. A gensym gives
   a new keyword holding it, spelled as the gensym's base and not
   interned. Anything else gives the interned keyword of its str, with
   leading and trailing colons dropped. New reference, or NULL with an
   exception set.
*/
PyObject *KosKeyword_FromString(PyObject *name);


/**
   A gensym over base under marks, a non-empty sequence of ints. base
   is an exact symbol, or a gensym, which the result is derived from.
   Every call makes a new object: a gensym is in no table, and two
   made from the same base and marks are distinct. Under several marks
   each older one is made too, as the parent of the next. New
   reference, or NULL with an exception set.
*/
PyObject *KosGensym_New(PyObject *base, PyObject *marks);


/**
   KosGensym_New with an origin, the name of the module whose template
   wrote the symbol, or NULL for none. A gensym base keeps the origin
   it has, and an origin given with one is refused with TypeError; a
   gensym base with no origin takes the one given. New
   reference, or NULL with an exception set.
*/
PyObject *KosGensym_NewWithOrigin(
    PyObject *base,
    PyObject *marks,
    PyObject *origin);


/**
   A gensym under a fresh mark, spelled from name: a str or symbol
   becomes the base, a gensym is extended by one more mark, and NULL
   spells "<gensym>". Candidates the predicate rejects are released
   and the mark advances until one is accepted. New reference, or
   NULL with an exception set.
*/
PyObject *KosGensym_FromString(PyObject *name, PyObject *predicate);


/**
   The next expansion mark. The counter is seeded once per process
   from a random 32-bit base, so the spellings one process mints are
   unlikely to repeat those a module compiled in another process
   carries; the chance is the birthday bound over 32 bits, not zero.
*/
unsigned long long KosGensym_NextMark(void);


/* === unit lifecycle === */


int koskari_atom_init(PyObject *mod);
int koskari_atom_clear(PyObject *mod);


#endif


// The end.
