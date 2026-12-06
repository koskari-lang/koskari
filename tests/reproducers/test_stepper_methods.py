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
A step awaitable's methods called from Koskari

send, throw, close and __next__ on the awaitable a generator's
__anext__, asend, athrow or aclose returns take the step on the
calling evaluator: an await in the generator suspends the caller, the
demand path refuses it, and the call answers in the coroutine protocol
when the step is over.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'stepper_methods.ki')

_REUSE = "cannot reuse already awaited __anext__()/asend()"


class TestStepperMethods(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.stepper_methods')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_send_raises_the_element(self):
        ns = await self.load()
        agen = ns['plain']()
        self.assertEqual(
            await ns['send-it'](agen.__anext__(), None), ["stop", 1])
        self.assertEqual(
            await ns['send-it'](agen.__anext__(), None), ["end"])


    async def test_next_raises_the_element(self):
        ns = await self.load()
        agen = ns['plain']()
        self.assertEqual(await ns['next-it'](agen.__anext__()), ["stop", 1])
        self.assertEqual(await ns['next-it'](agen.__anext__()), ["end"])


    async def test_send_completes_a_step_that_awaits(self):
        ns = await self.load()
        agen = ns['sleepy']()
        self.assertEqual(
            await ns['send-it'](agen.__anext__(), None), ["stop", 1])


    async def test_bound_send_completes_a_step_that_awaits(self):
        ns = await self.load()
        agen = ns['sleepy']()
        self.assertEqual(
            await ns['bound-send'](agen.__anext__(), None), ["stop", 1])


    async def test_send_refuses_suspension_under_demand(self):
        ns = await self.load()
        agen = ns['sleepy']()
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['raw-send'], agen.__anext__(), None)


    async def test_send_on_an_asend_awaitable(self):
        ns = await self.load()
        agen = ns['echo']()
        self.assertEqual(await agen.__anext__(), 0)
        # None leaves the value asend was given; another takes its place
        self.assertEqual(
            await ns['send-it'](agen.asend(5), None), ["stop", 5])
        self.assertEqual(
            await ns['send-it'](agen.asend(5), 6), ["stop", 6])


    async def test_throw_is_raised_in_the_generator(self):
        ns = await self.load()
        agen = ns['catcher']()
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(
            await ns['throw-it'](agen.__anext__(), ValueError("boom")),
            ["stop", "caught"])


    async def test_send_on_an_athrow_awaitable(self):
        ns = await self.load()
        agen = ns['catcher']()
        self.assertEqual(await agen.__anext__(), 1)
        step = agen.athrow(ValueError("boom"))
        self.assertEqual(
            await ns['send-it'](step, 5),
            ["RuntimeError",
             "can't send non-None value to a just-started coroutine"])
        self.assertEqual(await ns['send-it'](step, None), ["stop", "caught"])


    async def test_send_on_an_aclose_awaitable(self):
        ns = await self.load()
        log = []
        agen = ns['cleanup'](log)
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(
            await ns['send-it'](agen.aclose(), None), ["stop", None])
        self.assertEqual(log, ["cleaned"])


    async def test_close_completes_a_cleanup_that_awaits(self):
        ns = await self.load()
        log = []
        agen = ns['cleanup'](log)
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(
            await ns['close-it'](agen.__anext__()), ["returned", None])
        self.assertEqual(log, ["cleaned"])


    async def test_a_spent_awaitable_is_refused(self):
        ns = await self.load()
        agen = ns['plain']()
        step = agen.__anext__()
        self.assertEqual(await step, 1)
        self.assertEqual(
            await ns['send-it'](step, None), ["RuntimeError", _REUSE])
        self.assertEqual(
            await ns['next-it'](step), ["RuntimeError", _REUSE])
        self.assertEqual(await ns['close-it'](step), ["returned", None])


    async def test_an_awaitable_taken_from_koskari_is_spent(self):
        ns = await self.load()
        agen = ns['plain']()
        step = agen.__anext__()
        self.assertEqual(await ns['send-it'](step, None), ["stop", 1])
        self.assertEqual(
            await ns['send-it'](step, None), ["RuntimeError", _REUSE])
        with self.assertRaisesRegex(RuntimeError, "cannot reuse"):
            await step


    async def test_an_awaitable_python_started_is_refused(self):
        ns = await self.load()
        fut = asyncio.get_running_loop().create_future()

        async def pause():
            await fut

        agen = ns['waiting'](pause)
        step = agen.__anext__()
        self.assertIs(step.send(None), fut)
        self.assertEqual(
            await ns['send-it'](step, None), ["RuntimeError", _REUSE])
        fut.set_result(None)
        with self.assertRaises(StopIteration) as stop:
            step.send(None)
        self.assertEqual(stop.exception.value, 1)


    async def test_send_from_the_body_under_a_python_step(self):
        ns = await self.load()
        box = [None]
        agen = ns['stepping-itself'](box)
        self.assertEqual(await agen.__anext__(), 1)
        step = agen.__anext__()
        box[0] = step
        self.assertEqual(await step, 2)
        self.assertEqual(
            box[1], ["ValueError", "generator already executing"])


    async def test_method_attributes(self):
        ns = await self.load()
        step = ns['plain']().__anext__()
        self.assertEqual(type(step).send.__name__, "send")
        self.assertIs(step.send.__self__, step)
        self.assertEqual(step.send.__name__, "send")
        self.assertIn("send", repr(type(step).send))
        step.close()


    async def test_from_python_unchanged(self):
        ns = await self.load()
        agen = ns['plain']()
        step = agen.__anext__()
        with self.assertRaises(StopIteration) as stop:
            step.send(None)
        self.assertEqual(stop.exception.value, 1)
        step = agen.__anext__()
        with self.assertRaises(StopAsyncIteration):
            next(step)
        self.assertIsNone(step.close())


# The end.
