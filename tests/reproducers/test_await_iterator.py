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
tests.reproducers.test_await_iterator

Full-stack reproducer: a Koskari coroutine and a defer are awaitables
and not iterators. Their __await__ returns one iterator type, which
carries the send, throw and close of the awaitable for a Python
awaiter, and the iteration forms refuse the awaitable itself.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import os
import types
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'await_iterator.ki')


class TestAwaitIterator(unittest.IsolatedAsyncioTestCase):
    """
    The iterator a coroutine's and a defer's __await__ return
    """

    async def load(self):
        mod = new_module('tests.reproducers.await_iterator')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    # === the coroutine ===


    async def test_coroutine_await_returns_an_iterator(self):
        ns = await self.load()
        coro = ns['work'](ns['idle'])
        it = coro.__await__()
        self.assertIsNot(it, coro)
        self.assertIs(iter(it), it)
        with self.assertRaises(StopIteration) as stop:
            next(it)
        self.assertEqual(stop.exception.value, 7)


    async def test_coroutine_is_not_an_iterator(self):
        ns = await self.load()
        coro = ns['work'](ns['idle'])
        with self.assertRaises(TypeError):
            next(coro)
        with self.assertRaises(TypeError):
            iter(coro)
        coro.close()


    async def test_python_awaits_a_coroutine(self):
        ns = await self.load()
        self.assertEqual(await ns['work'](ns['nap']), 7)
        self.assertEqual(await ns['work'](ns['idle']), 7)


    async def test_a_task_runs_a_coroutine(self):
        ns = await self.load()
        task = asyncio.ensure_future(ns['work'](ns['nap']))
        self.assertEqual(await task, 7)


    async def test_iterator_send(self):
        ns = await self.load()
        coro = ns['work'](ns['nap'])
        it = coro.__await__()
        # the pause suspends once, handing its bare yield to the sender
        self.assertIsNone(it.send(None))
        with self.assertRaises(StopIteration) as stop:
            it.send(None)
        self.assertEqual(stop.exception.value, 7)


    async def test_iterator_throw(self):
        ns = await self.load()
        coro = ns['work'](ns['nap'])
        it = coro.__await__()
        it.send(None)
        with self.assertRaisesRegex(ValueError, "boom"):
            it.throw(ValueError("boom"))


    async def test_iterator_close(self):
        ns = await self.load()
        coro = ns['work'](ns['nap'])
        it = coro.__await__()
        it.send(None)
        self.assertIsNone(it.close())
        with self.assertRaises((RuntimeError, StopIteration)):
            coro.send(None)


    async def test_second_await_of_a_waiting_coroutine_is_refused(self):
        ns = await self.load()
        coro = ns['work'](ns['nap'])
        it = coro.__await__()
        it.send(None)
        with self.assertRaisesRegex(RuntimeError, "awaited already"):
            coro.__await__()
        it.close()


    async def test_python_yield_from_refuses_a_coroutine(self):
        ns = await self.load()
        coro = ns['work'](ns['idle'])

        @types.coroutine
        def delegating():
            return (yield from coro)

        with self.assertRaises(TypeError):
            await delegating()
        coro.close()


    # === the defer ===


    async def test_defer_await_returns_the_same_iterator_type(self):
        ns = await self.load()
        coro = ns['work'](ns['idle'])
        handle = await ns['deferred'](ns['nap'])
        it = handle.__await__()
        self.assertIsNot(it, handle)
        self.assertIs(type(it), type(coro.__await__()))
        coro.close()
        it.close()


    async def test_defer_is_not_an_iterator(self):
        ns = await self.load()
        handle = await ns['deferred'](ns['nap'])
        with self.assertRaises(TypeError):
            next(handle)
        with self.assertRaises(TypeError):
            iter(handle)
        handle.close()


    async def test_python_awaits_a_defer(self):
        ns = await self.load()
        self.assertEqual(await (await ns['deferred'](ns['nap'])), 7)
        self.assertEqual(await (await ns['deferred'](ns['idle'])), 7)


    # === a step of an async generator ===


    async def test_step_await_returns_the_same_iterator_type(self):
        ns = await self.load()
        coro = ns['work'](ns['idle'])
        step = ns['ticks'](ns['nap']).__anext__()
        it = step.__await__()
        self.assertIsNot(it, step)
        self.assertIs(type(it), type(coro.__await__()))
        coro.close()
        it.close()


    async def test_step_is_not_an_iterator(self):
        ns = await self.load()
        step = ns['ticks'](ns['idle']).__anext__()
        with self.assertRaises(TypeError):
            next(step)
        with self.assertRaises(TypeError):
            iter(step)
        self.assertFalse(hasattr(step, '__next__'))
        step.close()


    async def test_python_awaits_a_step(self):
        ns = await self.load()
        agen = ns['ticks'](ns['nap'])
        self.assertEqual(await agen.__anext__(), 1)
        self.assertEqual(await agen.asend(None), 2)
        with self.assertRaises(StopAsyncIteration):
            await agen.__anext__()


    async def test_python_async_for(self):
        ns = await self.load()
        out = []
        async for x in ns['ticks'](ns['nap']):
            out.append(x)
        self.assertEqual(out, [1, 2])


    async def test_step_iterator_send(self):
        ns = await self.load()
        step = ns['ticks'](ns['nap']).__anext__()
        it = step.__await__()
        self.assertIsNone(it.send(None))
        with self.assertRaises(StopIteration) as stop:
            it.send(None)
        self.assertEqual(stop.exception.value, 1)


    async def test_iteration_refuses_a_step(self):
        ns = await self.load()
        await self.check_refused(
            ns, lambda: ns['ticks'](ns['idle']).__anext__())


    # === the iteration forms refuse both ===


    async def check_refused(self, ns, make):
        """
        Each iteration form refuses what make() returns, and leaves it
        unstarted
        """

        for name in ('next-of', 'iter-of', 'collect', 'unpack'):
            target = make()
            with self.subTest(form=name):
                with self.assertRaises(TypeError):
                    await ns[name](target)
            target.close()


    async def test_iteration_refuses_a_coroutine(self):
        ns = await self.load()
        await self.check_refused(ns, lambda: ns['work'](ns['idle']))


    async def test_iteration_refuses_a_defer(self):
        ns = await self.load()
        handles = []
        for _ in range(4):
            handles.append(await ns['deferred'](ns['nap']))
        await self.check_refused(ns, handles.pop)


# The end.
