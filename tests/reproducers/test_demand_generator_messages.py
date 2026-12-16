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
tests.reproducers.test_demand_generator_messages

A demand generator's errors call it a generator, as Python's do, and an
async generator's call it an async generator

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import unittest

from unittest.mock import patch

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
def stubborn []:
  ;; yields again in place of ending
  try:
    (yield 1)
  except [GeneratorExit]:
    (yield 2)

var sync-stubborn (demand stubborn)

def send-first [make]:
  (iter-send (make) 5)

def delegating [source]:
  (yield-from source)

def close-delegating [make]:
  var outer (delegating (make))
  (iter-next outer)
  (iter-close outer)
"""


FIRST_SEND = "can't send non-None value to a just-started "
IGNORED = " ignored GeneratorExit"


class TestDemandGeneratorMessages(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        module = new_module("demand_generator_messages")
        vars(module)["__file__"] = "<demand_generator_messages>"
        await load_module_source_async(module, SRC)
        return vars(module)


    async def test_a_first_send_of_a_value(self):
        ns = await self.load()
        for make, name in (('sync-stubborn', "generator"),
                           ('stubborn', "async generator")):
            with self.subTest(make=make):
                with self.assertRaises(TypeError) as caught:
                    await ns['send-first'](ns[make])
                self.assertEqual(str(caught.exception), FIRST_SEND + name)

        with self.assertRaises(TypeError) as caught:
            ns['sync-stubborn']().send(5)
        self.assertEqual(str(caught.exception), FIRST_SEND + "generator")


    async def test_a_delegate_that_ignores_its_close(self):
        ns = await self.load()
        for make, name in (('sync-stubborn', "generator"),
                           ('stubborn', "async generator")):
            with self.subTest(make=make):
                with self.assertRaises(RuntimeError) as caught:
                    await ns['close-delegating'](ns[make])
                self.assertEqual(str(caught.exception), name + IGNORED)


    async def test_a_dropped_generator_that_ignores_its_close(self):
        ns = await self.load()
        seen = []

        def hook(unraisable):
            seen.append(str(unraisable.exc_value))

        with patch('sys.unraisablehook', hook):
            made = ns['sync-stubborn']()
            self.assertEqual(next(made), 1)
            del made
        self.assertEqual(seen, ["generator" + IGNORED])


# The end.
