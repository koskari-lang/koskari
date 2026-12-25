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
tests.lib.test_exception_class_refs

The exception classes koskari.lib creates stay alive, and the evaluator
keeps raising and matching them, after the module attribute naming one
is deleted

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import gc
import types
import unittest
import weakref

import pytest

import koskari.lib as lib
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_lib


SRC = """
(define [catcher exc-class]
  (try (raise (exc-class "pizza")) [[e exc-class] "caught"]))

(define [escape invoke]
  (call/cc (lambda [k] (invoke k "beer") "not reached")))

(define [capture box x]
  (call/cc (lambda [k] (set! (item box 0) k) x)))

(define [waiter aw] (await aw))
"""


@types.coroutine
def one_step():
    yield "suspended"
    return "woken"


class Suspender:

    def __await__(self):
        return one_step()


def invoke(fn, *args):
    return fn(*args)


class TestExceptionClassOutlivesAttribute(unittest.IsolatedAsyncioTestCase):
    """
    Deleting koskari.lib.NAME leaves the class NAME alive, since the
    extension holds a reference of its own
    """

    async def load(self):
        module = new_module("exception_class_refs")
        vars(module)["__file__"] = "<exception_class_refs>"
        await load_module_source_async(module, SRC, layout=False)
        return vars(module)


    def delete_attribute(self, name):
        """
        Delete koskari.lib.NAME and collect. The class must survive
        that; the attribute is restored at cleanup.

        :param name: the attribute naming an exception class
        :return: the class
        """

        ref = weakref.ref(getattr(lib, name))
        delattr(lib, name)
        gc.collect()

        cls = ref()
        self.assertIsNotNone(cls, f"only the module dict held {name}")
        self.addCleanup(setattr, lib, name, cls)
        return cls


    async def test_continuation_apply(self):
        mod = await self.load()
        self.delete_attribute("KoskariContinuationApply")

        # every raise the evaluator handles is matched against the class
        self.assertEqual(lib.demand(mod["catcher"])(ValueError), "caught")

        # a continuation called from Python raises the class into the
        # evaluator that owns it
        self.assertEqual(lib.demand(mod["escape"])(invoke), "beer")


    async def test_continuation_dead(self):
        mod = await self.load()
        cls = self.delete_attribute("KoskariContinuationDead")

        box = [None]
        self.assertEqual(lib.demand(mod["capture"])(box, "tacos"), "tacos")
        with self.assertRaises(cls):
            box[0]("tacos")


    async def test_sync_violation(self):
        mod = await self.load()
        cls = self.delete_attribute("KoskariSyncViolation")

        with self.assertRaises(cls):
            lib.demand(mod["waiter"])(Suspender())


    async def test_continuation_error(self):
        cls = self.delete_attribute("KoskariContinuationError")
        self.assertTrue(issubclass(cls, BaseException))


# The end.
