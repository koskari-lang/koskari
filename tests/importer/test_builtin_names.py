# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
Tests that the functions among the builtins carry the names they are
bound under and are found again through koskari.builtins

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import pickle
import unittest

import pytest


pytestmark = pytest.mark.phase_basics


class TestBuiltinFunctionNames(unittest.TestCase):
    """
    A builtin function shows the name a program calls it by, whether it
    is written in Python or in Koskari
    """

    def lookup(self, name):
        import koskari.builtins as builtins

        return vars(builtins)[name]

    def test_python_function_shows_its_bound_name(self):
        fn = self.lookup("build-proper")
        self.assertEqual(fn.__name__, "build-proper")
        self.assertIn("build-proper", repr(fn))

    def test_python_function_pickles_by_reference(self):
        fn = self.lookup("build-proper")
        self.assertIs(pickle.loads(pickle.dumps(fn)), fn)

    def test_koskari_function_pickles_by_reference(self):
        fn = self.lookup("second")
        self.assertIs(pickle.loads(pickle.dumps(fn)), fn)

    def test_alias_keeps_a_name_it_is_bound_under(self):
        import koskari.builtins as builtins

        fn = self.lookup("second")
        self.assertIs(vars(builtins)[fn.__name__], fn)


class TestBuiltinSyntaxNames(unittest.TestCase):
    """
    A syntax or layout among the builtins shows what it is and the form
    it handles
    """

    def lookup(self, name):
        import koskari.builtins as builtins

        return vars(builtins)[name]

    def test_python_registered_syntax(self):
        self.assertEqual(
            repr(self.lookup("compile/cond")), "<koskari syntax cond>")

    def test_bootstrap_defined_syntax(self):
        self.assertEqual(
            repr(self.lookup("compile/when")), "<koskari syntax when>")

    def test_layout(self):
        self.assertEqual(
            repr(self.lookup("layout/if")), "<koskari layout if>")


# The end.
