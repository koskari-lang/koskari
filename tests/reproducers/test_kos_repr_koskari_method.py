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
tests.reproducers.test_kos_repr_koskari_method

Full-stack reproducer: a class defined in Koskari whose __kos_repr__ is
a Koskari function. kos_repr on an instance finds the method on the
class and must call it with no arguments beyond self. kos_repr on such
a class is the metaclass's business: the class is never handed the
method its instances carry.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.lib import kos_repr
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(var C
  (build-class C ()
    (def __kos_repr__ [self] "custom repr")))
(var inst (C))
"""


META_SRC = """
(class Menu (type)
  (def __repr__ [cls] "<menu>"))
(class Pizza [meta: Menu]
  (def __kos_repr__ [self] "pizza"))
(class Board (type)
  (def __kos_repr__ [cls] "(board)"))
(class Tacos [meta: Board]
  (def __kos_repr__ [self] "tacos"))
(var slice (Pizza))
(var plate (Tacos))
"""


class TestKosReprKoskariMethod(unittest.IsolatedAsyncioTestCase):

    async def test_kos_repr_calls_koskari_method(self):
        module = new_module("kos_repr_method")
        vars(module)["__file__"] = "<kos_repr_method>"
        await load_module_source_async(module, SRC, layout=False)
        self.assertEqual("custom repr", kos_repr(vars(module)["inst"]))


    async def test_kos_repr_of_class_goes_to_the_metaclass(self):
        module = new_module("kos_repr_metaclass")
        vars(module)["__file__"] = "<kos_repr_metaclass>"
        await load_module_source_async(module, META_SRC, layout=False)
        found = vars(module)
        self.assertEqual("pizza", kos_repr(found["slice"]))
        self.assertEqual("<menu>", kos_repr(found["Pizza"]))
        self.assertEqual("tacos", kos_repr(found["plate"]))
        self.assertEqual("(board)", kos_repr(found["Tacos"]))


# The end.
