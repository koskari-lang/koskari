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
tests.reproducers.test_extern_heads

A macro or special a template names in call position is the one the
module that defined the template sees, whatever the use site binds

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import pytest

from .externs_fixture import ModulesCase


pytestmark = pytest.mark.phase_reproducers


PROVIDER = """
(define-syntax inner
  (syntax-rules [] [(inner x) (cons 'provider x nil)]))

(define-syntax outer
  (syntax-rules [] [(outer x) (inner x)]))

(define-syntax outer-raw
  (syntax-rules [] [(outer-raw x) (-'inner x)]))

(define-syntax outer-missing
  (syntax-rules [] [(outer-missing x) (absent x)]))
"""


RIVAL = """
(define-syntax inner
  (syntax-rules [] [(inner x) (cons 'user x nil)]))
"""


class TestExternHeads(ModulesCase):


    def setUp(self):
        super().setUp()
        self.module("exh_provider", PROVIDER)


    def assert_tag(self, value, tag):
        self.assertEqual(str(value.car), tag)


    def test_unexported_macro(self):
        """
        The use site neither imports the inner macro nor has one of
        its name
        """

        mod = self.module("exh_u1", """
        (import-from exh_provider compile/outer)
        (var result (outer 1))
        """)
        self.assert_tag(mod.result, "provider")


    def test_use_site_macro_does_not_replace_it(self):
        mod = self.module("exh_u2", f"""
{RIVAL}
(import-from exh_provider compile/outer)
(var result (outer 1))
(var own (inner 1))
""")
        self.assert_tag(mod.result, "provider")
        self.assert_tag(mod.own, "user")


    def test_let_syntax_around_the_use_does_not_replace_it(self):
        mod = self.module("exh_u3", """
        (import-from exh_provider compile/outer)
        (var result
          (let-syntax inner
              (syntax-rules [] [(inner x) (cons 'local x nil)])
            #[(outer 1) (inner 1)]))
        """)
        self.assert_tag(mod.result[0], "provider")
        self.assert_tag(mod.result[1], "local")


    def test_raw_head_is_the_use_sites(self):
        mod = self.module("exh_u4", f"""
{RIVAL}
(import-from exh_provider compile/outer-raw)
(var result (outer-raw 1))
""")
        self.assert_tag(mod.result, "user")


    def test_head_the_origin_lacks_is_a_call(self):
        with self.assertRaises(NameError) as caught:
            self.module("exh_u5", """
            (define-syntax absent
              (syntax-rules [] [(absent x) (cons 'user x nil)]))
            (import-from exh_provider compile/outer-missing)
            (var result (outer-missing 1))
            """)
        self.assertIn(
            "name 'absent' is not bound in module 'exh_provider'",
            str(caught.exception))


    def test_macro_the_same_expansion_defines_comes_first(self):
        mod = self.module("exh_u6", """
        (define-syntax helper
          (syntax-rules [] [(helper x) (cons 'module x nil)]))
        (define-syntax with-helper
          (syntax-rules []
            [(with-helper x)
             (let-syntax helper
                 (syntax-rules [] [(helper y) (cons 'expansion y nil)])
               (helper x))]))
        (var result (with-helper 1))
        """)
        self.assert_tag(mod.result, "expansion")


    def test_core_macros_heads(self):
        """
        unless expands through a core head; a module that defines
        its own form of that name leaves the core macro alone
        """

        mod = self.module("exh_u7", """
        (define-syntax if
          (syntax-rules [] [(if x ...) 'mine]))
        (define-syntax cond
          (syntax-rules [] [(cond x ...) 'mine]))
        (var ran (unless False 'core))
        (var own (cond 1))
        """)
        self.assertEqual(str(mod.ran), "core")
        self.assertEqual(str(mod.own), "mine")


# The end.
