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
tests.reproducers.test_generator_self_close

A generator body that closes the iterator driving it, or an async
generator body that closes the __anext__ awaitable driving it, gets
the refusal Python gives a running generator and carries on; the
adapter it was driven through stays intact.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import os
import unittest
import weakref

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import DemandIterator, KosMap
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers


_SCRIPT = os.path.join(os.path.dirname(__file__), 'scripts',
                       'generator_self_close.ki')


class TestGeneratorSelfClose(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('generator_self_close')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)

    async def test_body_closing_its_own_iterator(self):
        ns = await self.load()
        box = [None]
        it = iter(ns['g'](box))
        box[0] = it
        self.assertEqual(1, next(it))
        self.assertEqual(2, next(it))
        self.assertEqual(1, len(box[1:]))
        self.assertIn("already executing", box[1])

    async def test_body_closing_its_own_anext_awaitable(self):
        ns = await self.load()
        box = [None]
        agen = ns['g'](box)
        self.assertEqual(1, await agen.__anext__())
        step = agen.__anext__()
        box[0] = step
        self.assertEqual(2, await step)
        self.assertEqual(1, len(box[1:]))
        self.assertIn("already executing", box[1])


class Suspend:
    """
    An awaitable that suspends once, so a step of the generator
    awaiting it is left mid-await
    """

    def __await__(self):
        return (yield "suspended")


def nothing():
    return None


def reenter(box, verb):
    if verb == 'send':
        return box[0].send(None)
    if verb == 'throw':
        return box[0].throw(ValueError("again"))
    return box[0].close()


class TestCleanupReenteringClose(unittest.IsolatedAsyncioTestCase):
    """
    The close of an anext awaitable runs the generator's cleanup. A
    send, throw or close of that awaitable from the cleanup is refused
    as one from a step is, and the close completes
    """

    async def load(self):
        mod = new_module('generator_self_close')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    def assert_refused(self, log):
        self.assertEqual(1, len(log))
        self.assertEqual('ValueError', log[0][0])
        self.assertIn("already executing", log[0][1])


    async def close_mid_await(self, verb):
        ns = await self.load()
        box = [None]
        log = []
        agen = ns['cleanup'](Suspend, lambda: reenter(box, verb), log)
        step = agen.__anext__()
        self.assertEqual("suspended", step.send(None))
        box[0] = step
        self.assertIsNone(step.close())
        self.assert_refused(log)


    async def test_close_mid_await_cleanup_closes(self):
        await self.close_mid_await('close')


    async def test_close_mid_await_cleanup_sends(self):
        await self.close_mid_await('send')


    async def test_close_mid_await_cleanup_throws(self):
        await self.close_mid_await('throw')


    async def close_unstarted(self, verb):
        ns = await self.load()
        box = [None]
        log = []
        alive = []

        def act():
            try:
                return reenter(box, verb)
            finally:
                alive.append(ref() is not None)

        agen = ns['cleanup'](nothing, act, log)
        self.assertEqual(1, await agen.__anext__())
        step = agen.__anext__()
        box[0] = step
        ref = weakref.ref(agen)
        del agen
        self.assertIsNone(step.close())
        self.assertEqual([True], alive)
        self.assert_refused(log)


    async def test_close_unstarted_cleanup_closes(self):
        await self.close_unstarted('close')


    async def test_close_unstarted_cleanup_sends(self):
        await self.close_unstarted('send')


    async def test_close_unstarted_cleanup_throws(self):
        await self.close_unstarted('throw')


    async def test_close_unstarted_cleanup_closes_by_name(self):
        ns = await self.load()
        box = [None]
        log = []
        agen = ns['cleanup_closing'](box, log)
        self.assertEqual(1, await agen.__anext__())
        step = agen.__anext__()
        box[0] = step
        del agen
        self.assertIsNone(step.close())
        self.assert_refused(log)


    async def test_close_cleanup_in_a_map_source_finalizer(self):
        box = [None]
        log = []
        alive = []

        class Source:

            def __iter__(self):
                return self


            def __next__(self):
                return 1


            def __del__(self):
                try:
                    log.append(['ok', box[0].send(None)])
                except BaseException as e:
                    log.append([type(e).__name__, str(e)])
                alive.append(ref() is not None)

        def mapped(value):
            return value

        step = KosMap(mapped, Source()).__anext__()
        box[0] = step
        ref = weakref.ref(mapped)
        del mapped
        self.assertIsNone(step.close())
        self.assertEqual([True], alive)
        self.assert_refused(log)


    async def test_demand_iterator_close_cleanup_closes(self):
        ns = await self.load()
        box = [None]
        log = []
        alive = []

        def act():
            try:
                return box[0].close()
            finally:
                alive.append(ref() is not None)

        gen = ns['stubborn'](act, log)
        it = DemandIterator(gen)
        box[0] = it
        ref = weakref.ref(gen)
        del gen
        self.assertEqual(1, next(it))
        with self.assertRaises(RuntimeError) as caught:
            it.close()
        self.assertIn("ignored GeneratorExit", str(caught.exception))
        self.assertEqual([True], alive)
        self.assertEqual(1, len(log))
        self.assertEqual('ValueError', log[0][0])
        self.assertIn("already being iterated", log[0][1])


# The end.
