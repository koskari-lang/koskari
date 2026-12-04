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
tests.reproducers.test_pyiter_methods

Full-stack reproducer: send, throw, close and __next__ called by name
from Koskari on the iterator over a provider step it on the caller's
evaluator, under the caller's own demand state.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'pyiter_methods.ki')


class TestPyIterMethods(unittest.IsolatedAsyncioTestCase):
    """
    The iterator's methods called from Koskari
    """

    async def load(self):
        mod = new_module('tests.reproducers.pyiter_methods')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_send_delivers_the_value(self):
        ns = await self.load()
        self.assertEqual(await ns['send-echo'](), [0, 5, 6])


    async def test_send_suspends_an_async_caller(self):
        ns = await self.load()
        self.assertEqual(await ns['send-sleepy'](), [0, 7])


    async def test_send_refuses_suspension_under_demand(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['send-sleepy'])


    async def test_bound_send_suspends_an_async_caller(self):
        ns = await self.load()
        self.assertEqual(await ns['send-bound'](), [0, 7])


    async def test_the_end_raises_stop_iteration(self):
        ns = await self.load()
        self.assertEqual(await ns['next-at-end'](), [1, "stop", "stop"])


    async def test_next_reads_the_callers_parameters(self):
        ns = await self.load()
        self.assertEqual(await ns['next-leveled'](), [10, 10])


    async def test_throw_is_raised_at_the_yield(self):
        ns = await self.load()
        self.assertEqual(await ns['throw-caught'](), [1, "caught"])


    async def test_throw_into_a_finished_iterator(self):
        ns = await self.load()
        self.assertEqual(await ns['throw-finished'](), [1, "stop", "late"])


    async def test_close_completes_a_cleanup_that_awaits(self):
        ns = await self.load()
        self.assertEqual(await ns['close-cleanup'](),
                         ["cleaned", None, None])


    async def test_close_refuses_a_yield(self):
        ns = await self.load()
        self.assertEqual(await ns['close-stubborn'](),
                         "generator ignored GeneratorExit")


    async def test_send_from_the_body_is_refused(self):
        ns = await self.load()
        out = await ns['send-selfish']()
        self.assertEqual(out[:2], [1, 2])
        self.assertIn("already being iterated", out[2])


    async def test_send_from_the_body_under_a_python_step(self):
        ns = await self.load()
        box = [None]
        it = iter(ns['selfish'](box))
        box[0] = it
        self.assertEqual(next(it), 1)
        self.assertEqual(next(it), 2)
        self.assertIn("already executing", box[1])


    async def test_next_over_a_transform_suspends(self):
        ns = await self.load()
        self.assertEqual(await ns['next-mapped'](), [2, 4])


    async def test_send_carries_the_return_value(self):
        ns = await self.load()
        self.assertEqual(await ns['send-returns'](), [1, 9])


    async def test_send_in_tail_position(self):
        ns = await self.load()
        self.assertEqual(await ns['send-in-tail-position'](), [0, 7])


    async def test_method_attributes(self):
        ns = await self.load()
        it = iter(ns['one']())
        self.assertEqual(type(it).send.__name__, "send")
        self.assertIs(it.send.__self__, it)
        self.assertIn("send", repr(it.send))
        self.assertEqual(it.send(None), 1)
        self.assertEqual(type(it).__next__.__name__, "__next__")


# The end.
