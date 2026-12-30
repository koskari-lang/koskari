# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
tests.reproducers.test_extern_origin

A symbol an expansion introduces records the module that wrote it: the
module whose code built the transform, whichever module the macro is
used in

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import importlib
import sys
from unittest import mock

import pytest

from koskari.hygiene import finalize_expansion
from koskari.lib import demand_call, gensym, symbol
from koskari.serialize import compile_ki_file_to_kio
from koskari.types import is_nil, is_pair, is_symbol

from .externs_fixture import ModulesCase


pytestmark = pytest.mark.phase_reproducers


def symbols_in(form):
    """
    Every symbol in a form, spines and terminators included
    """

    while is_pair(form) and not is_nil(form):
        yield from symbols_in(form.car)
        form = form.cdr
    if is_symbol(form):
        yield form


class OriginCase(ModulesCase):


    def expansions(self, name, src):
        """
        Import a module and return it with every symbol its macro
        expansions produced, by base spelling
        """

        found = {}

        def record(*args):
            form = finalize_expansion(*args)
            for sym in symbols_in(form):
                found.setdefault(str(sym.base), []).append(sym)
            return form

        with mock.patch("koskari.syntax.finalize_expansion", record):
            mod = self.module(name, src)
        return mod, found


    def assert_origin(self, found, name, module):
        """
        Every marked atom of the name has the module as its origin. The
        defining forms carry a rule's source through unmarked
        """

        atoms = [sym for sym in found[name] if type(sym) is gensym]
        self.assertTrue(atoms)
        for sym in atoms:
            self.assertEqual(
                sym.origin, None if module is None else module.__name__)


class TestTemplateOrigin(OriginCase):


    def test_syntax_rules_arm(self):
        a = self.module("exo_a1", """
        (var helper-one 7)
        (define-syntax one (syntax-rules [] [(one x) (+ x helper-one)]))
        """)
        b, found = self.expansions("exo_b1", """
        (import-from exo_a1 compile/one helper-one)
        (var result (one 3))
        """)
        self.assertEqual(b.result, 10)
        self.assert_origin(found, "helper-one", a)


    def test_macro_rules_arm(self):
        """
        A quasiquoted symbol, and one the arm computed and returned
        bare, both take the arm's module
        """

        a = self.module("exo_a2", """
        (var written-two 7)
        (var computed-two 8)
        (define-syntax two
          (macro-rules []
            [(two x) `(+ ,x written-two)]
            [(two) (symbol "computed-two")]))
        """)
        b, found = self.expansions("exo_b2", """
        (import-from exo_a2 compile/two written-two computed-two)
        (var result #[(two 3) (two)])
        """)
        self.assertEqual(b.result, [10, 8])
        self.assert_origin(found, "written-two", a)
        self.assert_origin(found, "computed-two", a)


    def test_symbol_in_a_datum_is_unmarked(self):
        self.module("exo_a3", """
        (define-syntax three
          (macro-rules [] [(three) (datum (symbol "raw-three"))]))
        """)
        b, found = self.expansions("exo_b3", """
        (import-from exo_a3 compile/three)
        (var raw-three 5)
        (var result (three))
        """)
        self.assertEqual(b.result, 5)
        self.assertEqual(found["raw-three"], [symbol("raw-three")])


    def test_bare_arm(self):
        a = self.module("exo_a4", """
        (var helper-four 7)
        (define-syntax four (bare-syntax four (+ 1 helper-four)))
        """)
        b, found = self.expansions("exo_b4", """
        (import-from exo_a4 compile/four helper-four)
        (var result four)
        """)
        self.assertEqual(b.result, 8)
        self.assert_origin(found, "helper-four", a)


    def test_extension_takes_the_extending_module(self):
        a = self.module("exo_a5", """
        (var from-a 1)
        (define-syntax five (syntax-rules [] [(five) from-a]))
        """)
        b, found = self.expansions("exo_b5", """
        (import-from exo_a5 compile/five from-a)
        (var from-b 2)
        (extend-syntax five (syntax-rules [] [(five x) (+ x from-b)]))
        (var result #[(five) (five 10)])
        """)
        self.assertEqual(b.result, [1, 12])
        self.assert_origin(found, "from-a", a)
        self.assert_origin(found, "from-b", b)


    def test_generated_macro_keeps_the_outer_module(self):
        """
        A template written inside another macro's template was written
        by the outer macro's module
        """

        a = self.module("exo_a6", """
        (var inner-value 6)
        (define-syntax make-six
          (syntax-rules []
            [(make-six name)
             (define-syntax name
               (syntax-rules [] [(name x) (+ x inner-value)]))]))
        """)
        b, found = self.expansions("exo_b6", """
        (import-from exo_a6 compile/make-six inner-value)
        (make-six six)
        (var result (six 1))
        """)
        self.assertEqual(b.result, 7)
        self.assert_origin(found, "inner-value", a)


class TestLocalTransformers(OriginCase):
    """
    A transformer that lives in a scope records no origin
    """

    def test_let_syntax(self):
        mod, found = self.expansions("exo_l1", """
        (var result
          (let [[there 4]]
            (let-syntax here (syntax-rules [] [(here x) (+ x there)])
              (here 1))))
        """)
        self.assertEqual(mod.result, 5)
        self.assert_origin(found, "there", None)


    def test_macro_written_by_let_syntax_reads_its_module(self):
        self.module("exo_l6_pizza", """
        (var topping "pizza")
        (let-syntax def-reader (syntax-rules []
            [(def-reader name)
             (define-syntax name (syntax-rules [] [(name) topping]))])
          (def-reader read))
        """)
        tacos = self.module("exo_l6_tacos", """
        (import-from exo_l6_pizza compile/read)
        (var topping "tacos")
        (var result (read))
        """)
        self.assertEqual(tacos.result, "pizza")


    def test_without_origin_leaves_the_original(self):
        mod = self.module("exo_l3", """
        (define-syntax plain "Some text."
          (syntax-rules [] [(plain x) (+ x 1)]))
        (extend-syntax plain (bare-syntax plain 9))
        """)
        syn = getattr(mod, "compile/plain")
        self.assertEqual(syn.transforms[0].origin, mod.__name__)
        self.assertEqual(syn.bare.origin, mod.__name__)

        local = syn.without_origin()
        self.assertIsNone(local.transforms[0].origin)
        self.assertIsNone(local.bare.origin)
        self.assertEqual(local.name, syn.name)
        self.assertEqual(local.__doc__, syn.__doc__)
        self.assertEqual(syn.transforms[0].origin, mod.__name__)


    def test_python_transform_has_no_origin(self):
        import koskari.builtins as builtins

        syn = vars(builtins)["compile/let"]
        for transform in syn.transforms:
            self.assertIsNone(transform.origin)



class TestTemplateImport(OriginCase):


    def test_two_imports_under_one_root_bind_it_once(self):
        self.module("exo_r5", """
        (define-syntax two-imports
          (syntax-rules []
            [(two-imports)
             (begin
               (import xml.dom)
               (import xml.sax)
               (var seen xml))]))
        """)
        mod, found = self.expansions("exo_r6", """
        (import-from exo_r5 compile/two-imports)
        (two-imports)
        """)
        atoms = [sym for sym in found["seen"] if type(sym) is gensym]
        self.assertEqual(vars(mod)[str(atoms[0])].__name__, "xml")



class TestTemplateWrittenByATemplate(OriginCase):


    PIZZA = """
    (var slices 8)
    (var total 100)

    (define-syntax def-reader
      (syntax-rules []
        [(def-reader name)
         (define-syntax name (syntax-rules [] [(name) slices]))]))

    (define-syntax def-counter
      (syntax-rules []
        [(def-counter name start)
         (begin
           (var total start)
           (define-syntax name
             (syntax-rules [] [(name) total])))]))
    """


    def test_inner_template_free_name_reads_the_first_module(self):
        self.module("exo_t3_pizza", self.PIZZA)
        self.module("exo_t3_party", """
        (import-from exo_t3_pizza compile/def-reader)
        (var slices 2)
        (def-reader read)
        """)
        tacos = self.module("exo_t3_tacos", """
        (import-from exo_t3_party compile/read)
        (var slices 1)
        (var result (read))
        """)
        self.assertEqual(tacos.result, 8)



    def compiled_party(self, name, src):
        """
        Write a module, compile it to a .kio beside its source, and
        load it from that file
        """

        path = self.write(name, src)
        compile_ki_file_to_kio(path, path[:-2] + "kio", mod_name=name)
        sys.modules.pop(name, None)
        importlib.invalidate_caches()
        mod = importlib.import_module(name)
        self.assertTrue(mod.__file__.endswith(".kio"), mod.__file__)


    def test_free_name_from_a_compiled_module(self):
        self.module("exo_t5_pizza", self.PIZZA)
        self.compiled_party("exo_t5_party", """
        (import-from exo_t5_pizza compile/def-reader)
        (var slices 2)
        (def-reader read)
        """)
        tacos = self.module("exo_t5_tacos", """
        (import-from exo_t5_party compile/read)
        (var slices 1)
        (var result (read))
        """)
        self.assertEqual(tacos.result, 8)


    def test_keyword_formal_from_a_compiled_module(self):
        self.module("exo_t6_pizza", """
        (define-syntax def-maker
          (syntax-rules []
            [(def-maker name)
             (define-syntax name
               (syntax-rules [] [(name) (lambda [slices: 8] slices)]))]))
        """)
        self.compiled_party("exo_t6_party", """
        (import-from exo_t6_pizza compile/def-maker)
        (def-maker slicer)
        """)
        tacos = self.module("exo_t6_tacos", """
        (import-from exo_t6_party compile/slicer)
        (var result ((slicer)))
        """)
        self.assertEqual(tacos.result, 8)


    def test_pattern_variable_from_a_compiled_module(self):
        self.module("exo_t7_pizza", """
        (define-syntax def-adder
          (syntax-rules []
            [(def-adder name)
             (define-syntax name (syntax-rules [] [(name x) (+ x 1)]))]))
        """)
        self.compiled_party("exo_t7_party", """
        (import-from exo_t7_pizza compile/def-adder)
        (def-adder add1)
        """)
        tacos = self.module("exo_t7_tacos", """
        (import-from exo_t7_party compile/add1)
        (var result (add1 5))
        """)
        self.assertEqual(tacos.result, 6)


    def test_repeated_variable_from_a_compiled_module(self):
        self.module("exo_t8_pizza", """
        (define-syntax def-summer
          (syntax-rules []
            [(def-summer name)
             (define-syntax name
               (syntax-rules []
                 [(name x (... ...)) (+ x (... ...) 0)]))]))
        """)
        self.compiled_party("exo_t8_party", """
        (import-from exo_t8_pizza compile/def-summer)
        (def-summer total)
        """)
        tacos = self.module("exo_t8_tacos", """
        (import-from exo_t8_party compile/total)
        (var result (total 1 2 3))
        """)
        self.assertEqual(tacos.result, 6)


# The end.
