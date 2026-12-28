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
tests.reproducers.test_instance_call

Full-stack reproducer: an instance whose __call__ is a KosCallable is
called with CPython's binding rule. A function bound as __call__ takes
the instance as its receiver; a partial bound as __call__ is not a
descriptor and is called without it.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest

import pytest

from koskari.lib import get_frame_depth_limit
from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'instance_call.ki')


class TestInstanceCall(unittest.IsolatedAsyncioTestCase):
    """
    Instance calls from Koskari and from Python
    """

    async def load_module(self):
        mod = new_module('tests.reproducers.instance_call')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return mod


    async def test_method_from_koskari(self):
        mod = await self.load_module()
        self.assertEqual(await mod.method_from_koskari(), ("m", 2))


    async def test_method_from_python(self):
        mod = await self.load_module()
        m = mod.Method()
        m.tag = "p"
        self.assertEqual(await m(2), ("p", 2))


    async def test_bound_from_koskari(self):
        mod = await self.load_module()
        self.assertEqual(await mod.bound_from_koskari(), (1, 2))


    async def test_bound_in_tail(self):
        mod = await self.load_module()
        self.assertEqual(await mod.bound_in_tail(), (1, 3))


    async def test_bound_from_python(self):
        mod = await self.load_module()
        self.assertEqual(await mod.Bound()(2), (1, 2))


    async def test_bound_call_runs_on_the_calling_chain(self):
        """
        A non-tail recursion through a partial-bound __call__ meets the
        frame-depth limit, as a recursion on one chain does; a nested
        evaluator per level would reset it
        """

        mod = await self.load_module()
        self.assertEqual(await mod.bound_deep(200), 200)
        with self.assertRaisesRegex(RecursionError, "frame depth"):
            await mod.bound_deep(get_frame_depth_limit() + 500)


    async def test_instance_attribute_does_not_shadow(self):
        mod = await self.load_module()
        self.assertEqual(await mod.shadowed_from_koskari(), ("type", 2))
        m = mod.Method()
        m.tag = "type"
        m.__call__ = lambda x: ("instance", x)
        self.assertEqual(await m(2), ("type", 2))


    async def test_descriptor_call_in_expression(self):
        """
        An instance call through a __call__ whose __get__ returns it
        passes the arguments alone and leaves the operands around the
        call in place
        """

        mod = await self.load_module()
        self.assertEqual(
            await mod.descriptor_in_expression(),
            ("beer", ("keeps", True, ("tacos",)), "pizza"))


    async def test_descriptor_call_in_tail(self):
        mod = await self.load_module()
        self.assertEqual(
            await mod.descriptor_in_tail(mod.KeepsCall()),
            ("keeps", True, ("tacos",)))


    async def test_descriptor_get_result_is_called(self):
        """
        What __get__ returns is what the instance call runs
        """

        mod = await self.load_module()
        self.assertEqual(
            await mod.descriptor_in_tail(mod.GivesCall()),
            ("other", ("tacos",)))


    async def test_descriptor_get_raises(self):
        mod = await self.load_module()
        with self.assertRaises(ValueError):
            await mod.descriptor_in_tail(mod.RefusesCall())


    async def test_next_descriptor_get_result_is_called(self):
        """
        A __next__ whose __get__ returns a function is stepped by
        calling that function with no arguments
        """

        mod = await self.load_module()
        self.assertEqual(
            list(await mod.hands()), [("beer", ()), ("tacos", ())])


# The end.
