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
tests.reproducers.test_tail_call_finalizer

Full-stack reproducer: a tail call to an Expression, or to a native
function that takes a frame, reuses the caller's frame, and releasing
the caller's namespace can run a finalizer of one of its locals. What
that finalizer reads from the running context is the callee's
namespace, as it is for a tail call to a function, and never the
namespace being released

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import unittest

import pytest

from koskari.lib import Domain, NamespaceSpec, koskari_vars
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(def order [] "tacos")

(def serve [make f]
  (var topping (make))
  (f))

(def serve_from [make f it]
  (var topping (make))
  (f it))

(def serve_default [make f it]
  (var r ((lambda [topping: (make)] (f it))))
  r)

(def run [make f]
  (var r (serve make f))
  r)

(def run_from [make f it]
  (var r (serve_from make f it))
  r)

(var pick iter-next)
"""


def read_attribute():
    """
    The namespace attribute of the innermost running context
    """

    return Domain.get_stack()[0].namespace


def read_snapshot():
    """
    The namespace in the snapshot of the innermost running context
    """

    return Domain.get_stack()[0].snapshot()["namespace"]


READERS = {
    "namespace": read_attribute,
    "snapshot": read_snapshot,
    "koskari_vars": koskari_vars,
}


class Menu:
    """
    An iterator whose step records the namespace the context is
    acting in while the native callee's frame is current
    """

    def __init__(self, seen):
        self.seen = seen
        self.items = iter(("pizza", "beer"))


    def __iter__(self):
        return self


    def __next__(self):
        self.seen.append(read_attribute())
        return next(self.items)


def topping_type(reader, seen):
    """
    A class whose instances append what reader returns to seen when
    they are finalized

    :param reader: a callable of no arguments
    :param seen: the list to append to
    :return: the class
    """

    class Topping:

        def __del__(self):
            seen.append(reader())

    return Topping


class TestTailCallFinalizer(unittest.IsolatedAsyncioTestCase):
    """
    A finalizer run by a tail call's frame reuse reads the callee's
    namespace from the context
    """

    async def load(self):
        module = new_module("tail_call_finalizer")
        vars(module)["__file__"] = "<tail_call_finalizer>"
        await load_module_source_async(module, SRC, layout=False)
        return vars(module)


    async def test_expression_tail_call(self):
        mod = await self.load()
        for name, reader in READERS.items():
            with self.subTest(reader=name):
                seen = []
                ns = NamespaceSpec(None, (), ()).get_namespace(None)
                expr = mod["order"].code.expression(ns)
                result = await mod["run"](topping_type(reader, seen), expr)
                self.assertEqual(result, "tacos")
                self.assertEqual(len(seen), 1)
                self.assertIs(seen[0], expr.ns)


    async def test_native_tail_call(self):
        mod = await self.load()
        for name, reader in READERS.items():
            with self.subTest(reader=name):
                seen = []
                at_step = []
                result = await mod["run_from"](
                    topping_type(reader, seen), mod["pick"], Menu(at_step))
                self.assertEqual(result, "pizza")
                self.assertEqual(len(seen), 1)
                self.assertIs(seen[0], at_step[0])


    async def test_native_tail_call_releasing_the_function(self):
        # the lambda holds the topping as a default, and its frame holds
        # the last reference to the lambda
        mod = await self.load()
        seen = []
        at_step = []
        result = await mod["serve_default"](
            topping_type(read_attribute, seen), mod["pick"], Menu(at_step))
        self.assertEqual(result, "pizza")
        self.assertEqual(len(seen), 1)
        self.assertIs(seen[0], at_step[0])


# The end.
