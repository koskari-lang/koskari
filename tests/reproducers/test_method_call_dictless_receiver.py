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
tests.reproducers.test_method_call_dictless_receiver

A method called repeatedly through one call site resolves by its
receiver: a builtin and a __slots__ instance, which can hold no
instance attribute, get the class's method every time, and an
instance of a list subclass that is given its own attribute of the
method's name gets that attribute called, while its siblings still
get the list method.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SOURCE = '''def call_append [seq item]:
    (seq.append item)


def call_upper [text]:
    (text.upper)


def call_bump [box n]:
    (box.bump n)
'''


class Slotted:

    __slots__ = ("total", )


    def __init__(self):
        self.total = 0


    def bump(self, n):
        self.total += n
        return self.total


class Tacos(list):
    pass


class TestMethodCallDictlessReceiver(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        self.module = new_module("method_call_dictless_receiver")
        await load_module_source_async(self.module, SOURCE)


    async def test_builtin_receiver(self):
        mod = self.module
        seq = []
        for i in range(64):
            self.assertIsNone(await mod.call_append(seq, i))
        self.assertEqual(list(range(64)), seq)

        for _ in range(64):
            self.assertEqual("PIZZA", await mod.call_upper("pizza"))


    async def test_slots_receiver(self):
        mod = self.module
        box = Slotted()
        for i in range(64):
            self.assertEqual(i + 1, await mod.call_bump(box, 1))

        other = Slotted()
        self.assertEqual(5, await mod.call_bump(other, 5))
        self.assertEqual(64, box.total)


    async def test_list_subclass_given_its_own_attribute(self):
        mod = self.module
        seq = Tacos()
        for i in range(64):
            await mod.call_append(seq, i)
        self.assertEqual(list(range(64)), seq)

        own = Tacos()
        own.append = lambda item: ("own", item)
        self.assertEqual(("own", "beer"), await mod.call_append(own, "beer"))
        self.assertEqual([], own)

        self.assertIsNone(await mod.call_append(seq, "pizza"))
        self.assertEqual("pizza", seq[-1])

        del own.append
        self.assertIsNone(await mod.call_append(own, "tacos"))
        self.assertEqual(["tacos"], own)


# The end.
